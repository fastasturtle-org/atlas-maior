#include "runner/protocol.h"

#include <algorithm>
#include <format>

#include "cli/summary_json.h"
#include "util/json.h"
#include "util/json_value.h"
#include "util/web_origin.h"

namespace maior::runner {
namespace {

constexpr std::array<std::string_view, 1> kProbeFields{"op"};
constexpr std::array<std::string_view, 5> kScanFields{"op", "path", "files", "threads", "cross"};
constexpr std::array<std::string_view, 6> kBenchFields{"op",   "path", "runs",
                                                       "cold", "tool", "threads"};
constexpr std::array<std::string_view, 10> kServeFields{
    "op",         "path",  "client_pid",   "threads",  "port",
    "public_url", "token", "allow_delete", "no_cache", "cross"};

std::span<const std::string_view> fields_of(std::string_view op) {
  if (op == "probe") return kProbeFields;
  if (op == "scan") return kScanFields;
  if (op == "bench") return kBenchFields;
  if (op == "serve") return kServeFields;
  return {};
}

std::string joined(std::span<const std::string_view> names) {
  std::string text;
  for (const std::string_view name : names)
    text += std::format("{}{}", text.empty() ? "" : ", ", name);
  return text;
}

// Keeps only the first error; reads after that return nullopt.
class RequestReader {
 public:
  explicit RequestReader(const JsonValue& json) : json_(json) {}

  [[nodiscard]] const std::string& error() const { return error_; }

  std::optional<std::size_t> count(std::string_view key) {
    const JsonValue* value = present(key);
    if (value == nullptr) return std::nullopt;
    const JsonNumber* number = value->number();
    if (number != nullptr && number->count) return static_cast<std::size_t>(*number->count);
    fail(std::format("`{}` must be a whole number", key));
    return std::nullopt;
  }

  std::optional<bool> flag(std::string_view key) {
    const JsonValue* value = present(key);
    if (value == nullptr) return std::nullopt;
    if (const bool* flag = value->boolean()) return *flag;
    fail(std::format("`{}` must be true or false", key));
    return std::nullopt;
  }

  std::optional<std::string> text(std::string_view key) {
    const JsonValue* value = present(key);
    if (value == nullptr) return std::nullopt;
    if (const std::string* text = value->string()) return *text;
    fail(std::format("`{}` must be a string", key));
    return std::nullopt;
  }

  std::filesystem::path path() {
    const auto value = text("path");
    if (!value) {
      fail("missing field `path`");
      return {};
    }
    if (!std::filesystem::path(*value).is_absolute()) {
      fail(std::format("the path must be absolute: {}", *value));
    }
    return *value;
  }

  // A list of absolute paths, each a string without NUL.
  std::vector<std::filesystem::path> paths(std::string_view key) {
    std::vector<std::filesystem::path> paths;
    const JsonValue* value = present(key);
    if (value == nullptr) return paths;
    const auto* items = value->array();
    if (items == nullptr) {
      fail(std::format("`{}` must be a list of paths", key));
      return paths;
    }
    if (items->size() > kMaxCross) {
      fail(std::format("`{}` may have at most {} paths", key, kMaxCross));
      return paths;
    }
    for (const JsonValue& item : *items) {
      const std::string* text = item.string();
      if (text == nullptr || text->empty() || text->find('\0') != std::string::npos ||
          !std::filesystem::path(*text).is_absolute()) {
        fail(std::format("`{}` must be a list of absolute paths", key));
        return {};
      }
      paths.emplace_back(*text);
    }
    return paths;
  }

  void fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
  }

 private:
  // Missing and null both mean "default".
  const JsonValue* present(std::string_view key) const {
    const JsonValue* value = json_.find(key);
    return value != nullptr && !value->is_null() ? value : nullptr;
  }

  const JsonValue& json_;
  std::string error_;
};

std::expected<Request, std::string> read_request(const JsonValue& json) {
  if (json.object() == nullptr) return std::unexpected("a request must be a JSON object");
  const JsonValue* op_value = json.find("op");
  if (op_value == nullptr) return std::unexpected("missing field `op`");
  if (op_value->string() == nullptr) return std::unexpected("`op` must be a string");
  const std::string& op = *op_value->string();
  const auto allowed = fields_of(op);
  if (allowed.empty()) {
    return std::unexpected(
        std::format("unknown operation `{}`; the operations are: probe, scan, bench, serve", op));
  }
  for (const JsonMember& member : *json.object()) {
    if (std::ranges::find(allowed, member.key) == allowed.end()) {
      return std::unexpected(std::format("unknown field `{}` for op {}; the fields are: {}",
                                         member.key, op, joined(allowed)));
    }
  }
  if (op == "probe") return ProbeRequest{};

  RequestReader reader(json);
  if (op == "scan") {
    ScanRequest scan{.path = reader.path(),
                     .files = reader.count("files"),
                     .threads = reader.count("threads"),
                     .cross = reader.paths("cross")};
    if (!reader.error().empty()) return std::unexpected(reader.error());
    return scan;
  }
  if (op == "serve") {
    ServeRequest serve{.path = reader.path(),
                       .threads = reader.count("threads"),
                       .public_url = reader.text("public_url"),
                       .token = reader.text("token"),
                       .allow_delete = reader.flag("allow_delete").value_or(false),
                       .no_cache = reader.flag("no_cache").value_or(false),
                       .cross = reader.paths("cross")};
    const auto client = reader.count("client_pid");
    if (!client || *client == 0 || *client > INT32_MAX) {
      reader.fail("`client_pid` must be a process id");
    } else {
      serve.client_pid = static_cast<int>(*client);
    }
    if (const auto port = reader.count("port")) {
      if (*port == 0 || *port > UINT16_MAX) reader.fail("`port` must be from 1 to 65535");
      serve.port = static_cast<std::uint16_t>(*port);
    }
    if (serve.public_url && !parse_web_origin(*serve.public_url)) {
      reader.fail("`public_url` must be http://<host>[:<port>]");
    }
    if (serve.token && serve.token->empty()) reader.fail("`token` must not be empty");
    if (!reader.error().empty()) return std::unexpected(reader.error());
    return serve;
  }
  BenchRequest bench{
      .path = reader.path(),
      .runs = reader.count("runs").value_or(5),
      .cold = reader.flag("cold").value_or(false),
      .tool = reader.text("tool"),
      .threads = reader.count("threads"),
  };
  if (bench.tool) {
    const auto tool = parse_tool(*bench.tool);
    if (!tool) reader.fail(tool.error());
  }
  if (bench.runs == 0) reader.fail("runs must be at least 1");
  if (bench.cold && !bench.tool) reader.fail("a cold benchmark needs a tool");
  if (!reader.error().empty()) return std::unexpected(reader.error());
  return bench;
}

void write_paths(JsonWriter& json, std::string_view key,
                 const std::vector<std::filesystem::path>& paths) {
  if (paths.empty()) return;
  json.key(key);
  json.begin_array();
  for (const auto& path : paths) json.string(path.string());
  json.end_array();
}

void write_count(JsonWriter& json, std::string_view key, std::optional<std::size_t> value) {
  if (!value) return;
  json.key(key);
  json.integer(*value);
}

void write_text(JsonWriter& json, std::string_view key, const std::optional<std::string>& value) {
  if (!value) return;
  json.key(key);
  json.string(*value);
}

template <class T, class Write>
void write_or_null(JsonWriter& json, std::string_view key, const std::optional<T>& value,
                   Write write) {
  json.key(key);
  if (value) {
    write(*value);
  } else {
    json.null();
  }
}

std::optional<std::string> optional_text(const JsonFields& fields, std::string_view key) {
  const JsonValue* value = fields.optional(key);
  if (value == nullptr || value->string() == nullptr) return std::nullopt;
  return *value->string();
}

}  // namespace

std::expected<std::string, std::string> parse_tool(std::string_view name) {
  if (std::ranges::find(kToolNames, name) != kToolNames.end()) return std::string(name);
  return std::unexpected(
      std::format("unknown tool {}; the tools are: {}", name, joined(kToolNames)));
}

std::string_view op_name(const Request& request) {
  constexpr std::array<std::string_view, 4> kNames{"probe", "scan", "bench", "serve"};
  return kNames[request.index()];
}

std::expected<Request, std::string> parse_request(std::string_view text) {
  const auto json = parse_json(text);
  if (!json) return std::unexpected("invalid request: " + json.error());
  auto request = read_request(*json);
  if (!request) return std::unexpected("invalid request: " + request.error());
  return request;
}

std::string request_json(const Request& request) {
  JsonWriter json;
  json.begin_object();
  json.key("op");
  json.string(op_name(request));
  if (const auto* scan = std::get_if<ScanRequest>(&request)) {
    json.key("path");
    json.string(scan->path.string());
    write_count(json, "files", scan->files);
    write_count(json, "threads", scan->threads);
    write_paths(json, "cross", scan->cross);
  } else if (const auto* bench = std::get_if<BenchRequest>(&request)) {
    json.key("path");
    json.string(bench->path.string());
    json.key("runs");
    json.integer(bench->runs);
    json.key("cold");
    json.boolean(bench->cold);
    write_text(json, "tool", bench->tool);
    write_count(json, "threads", bench->threads);
  } else if (const auto* serve = std::get_if<ServeRequest>(&request)) {
    json.key("path");
    json.string(serve->path.string());
    json.key("client_pid");
    json.integer(static_cast<std::uint64_t>(serve->client_pid));
    write_count(json, "threads", serve->threads);
    write_count(json, "port", serve->port);
    write_text(json, "public_url", serve->public_url);
    write_text(json, "token", serve->token);
    if (serve->allow_delete) {
      json.key("allow_delete");
      json.boolean(true);
    }
    if (serve->no_cache) {
      json.key("no_cache");
      json.boolean(true);
    }
    write_paths(json, "cross", serve->cross);
  }
  json.end_object();
  return json.text();
}

std::string response_json(const Response& r) {
  JsonWriter json;
  json.begin_object();
  json.key("ok");
  json.boolean(r.ok);
  write_or_null(json, "op", r.op, [&](const std::string& op) { json.string(op); });
  write_or_null(json, "error", r.error, [&](const std::string& error) { json.string(error); });
  write_or_null(json, "full_disk_access", r.full_disk_access,
                [&](bool access) { json.boolean(access); });
  write_or_null(json, "access", r.access, [&](const Access& access) {
    json.begin_object();
    json.key("protected_dir");
    json.string(access.protected_dir.string());
    json.key("runner_can_list");
    json.boolean(access.runner_can_list);
    json.key("child_du_can_read");
    json.boolean(access.child_du_can_read);
    json.end_object();
  });
  json.key("runner_version");
  json.string(r.runner_version);
  json.key("runner_commit");
  json.string(r.runner_commit);
  if (r.scan) {
    json.key("scan");
    cli::write_summary(json, *r.scan);
  }
  if (r.bench) {
    json.key("bench");
    json.begin_object();
    json.key("report_stem");
    json.string(r.bench->report_stem);
    json.key("report_file");
    json.string(r.bench->report_file.string());
    json.end_object();
  }
  if (r.serve) {
    json.key("serve");
    json.begin_object();
    json.key("url");
    json.string(r.serve->url);
    json.key("pid");
    json.integer(static_cast<std::uint64_t>(r.serve->pid));
    json.end_object();
  }
  json.end_object();
  return json.text();
}

std::expected<Response, std::string> parse_response(std::string_view text) {
  const auto json = parse_json(text);
  if (!json) return std::unexpected(json.error());
  JsonFields fields(&*json);
  Response r{
      .ok = fields.boolean("ok"),
      .op = optional_text(fields, "op"),
      .error = optional_text(fields, "error"),
      .full_disk_access = std::nullopt,
      .access = std::nullopt,
      .runner_version = fields.text("runner_version"),
      .runner_commit = fields.text("runner_commit"),
      .scan = std::nullopt,
      .bench = std::nullopt,
      .serve = std::nullopt,
  };
  if (fields.optional("full_disk_access") != nullptr) {
    r.full_disk_access = fields.boolean("full_disk_access");
  }
  if (const JsonValue* value = fields.optional("access")) {
    JsonFields access(value);
    r.access = Access{
        .protected_dir = access.text("protected_dir"),
        .runner_can_list = access.boolean("runner_can_list"),
        .child_du_can_read = access.boolean("child_du_can_read"),
    };
    if (!access.ok()) return std::unexpected("bad `access` in the result");
  }
  if (const JsonValue* value = fields.optional("scan")) {
    r.scan = cli::read_summary(*value);
    if (!r.scan) return std::unexpected("bad `scan` in the result");
  }
  if (const JsonValue* value = fields.optional("bench")) {
    JsonFields bench(value);
    r.bench = BenchResult{.report_stem = bench.text("report_stem"),
                          .report_file = bench.text("report_file")};
    if (!bench.ok()) return std::unexpected("bad `bench` in the result");
  }
  if (const JsonValue* value = fields.optional("serve")) {
    JsonFields serve(value);
    const std::string url = serve.text("url");
    const std::uint64_t pid = serve.count("pid");
    if (!serve.ok() || pid == 0 || pid > INT32_MAX) {
      return std::unexpected("bad `serve` in the result");
    }
    r.serve = ServeResult{.url = url, .pid = static_cast<int>(pid)};
  }
  if (!fields.ok()) return std::unexpected("a field is missing or has the wrong type");
  return r;
}

}  // namespace maior::runner
