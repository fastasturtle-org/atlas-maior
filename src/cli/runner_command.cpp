#include "cli/runner_command.h"

#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <print>
#include <sstream>

#include "cli/report.h"
#include "runner/client.h"
#include "runner/protocol.h"
#include "scan/cross.h"
#include "scan/os.h"
#include "server/system.h"
#include "server/token_file.h"
#include "util/arg_reader.h"
#include "util/web_origin.h"

namespace maior::cli {
namespace {

using runner::Response;

constexpr std::string_view kUsage =
    "Send one request to the signed runner, which has its own Full Disk Access.\n"
    "\n"
    "Usage: maior runner probe [--json]\n"
    "       maior runner scan <PATH> [--json] [--threads <N>] [--files <N>] [--cross <DIR>]...\n"
    "       maior runner bench <PATH> [--runs <N>] [--cold] [--tool <NAME>] [--threads <N>]\n"
    "       maior runner serve <PATH> [--no-open] [--threads <N>] [--port <N>]\n"
    "                            [--public-url <URL>] [--token-file <FILE>] [--allow-delete] "
    "[--no-cache]\n"
    "                            [--cross <DIR>]...\n"
    "\n"
    "Options:\n"
    "      --json                Print the result as JSON (probe and scan)\n"
    "      --threads <N>         Worker threads of maior\n"
    "      --files <N>           File mode: list the N largest files\n"
    "      --runs <N>            Measured rounds of the benchmark [default: 5]\n"
    "      --cold                One measured run of one tool, no warm-up; needs --tool\n"
    "      --tool <NAME>         Only this tool: maior, maior-files, du, gdu, dua or pdu\n"
    "      --no-open             Do not open the browser (serve)\n"
    "      --port <N>            Port of the server on 127.0.0.1 (serve)\n"
    "      --public-url <URL>    Address of a local proxy in front of the server (serve)\n"
    "      --token-file <FILE>   Read the token from FILE, or write a new one there (serve);\n"
    "                            this command reads the file, not the runner\n"
    "      --no-cache            Do not read or save the shape of the last scan (serve)\n"
    "      --allow-delete        The server may delete items; each delete asks in a system\n"
    "                            dialog (serve)\n"
    "      --cross <DIR>         Enter this mount point too; a relative DIR is below <PATH>\n"
    "                            (scan and serve; repeat for more)\n"
    "      --timeout <SECS>      Time limit [default: probe 60, scan 3600, bench 21600; serve: 60\n"
    "                            until the URL is known, then until Ctrl-C]\n"
    "  -h, --help                Print help\n";

struct RunnerArgs {
  runner::Request request;
  bool json = false;
  bool open = true;
  std::chrono::seconds limit{60};
  std::optional<std::filesystem::path> token_file;
};

struct UsageError {
  std::string message;
};

std::expected<RunnerArgs, UsageError> parse(std::span<const std::string_view> args) {
  if (args.empty()) return std::unexpected(UsageError{"missing operation"});
  const std::string_view op = args.front();
  if (op != "probe" && op != "scan" && op != "bench" && op != "serve") {
    return std::unexpected(UsageError{std::format("unknown operation '{}'", op)});
  }
  RunnerArgs parsed;
  std::optional<std::string_view> path;
  std::optional<std::size_t> timeout, threads, files;
  std::size_t runs = 5;
  bool cold = false;
  std::optional<std::string> tool;
  std::optional<std::uint16_t> port;
  std::optional<std::string> public_url;
  bool allow_delete = false;
  bool no_cache = false;
  std::vector<std::string_view> cross;
  ArgReader reader(args.subspan(1));
  while (!reader.done()) {
    const std::string_view arg = reader.next();
    const bool scan_or_probe = op == "scan" || op == "probe";
    if (arg == "-h" || arg == "--help") return std::unexpected(UsageError{});
    if (arg == "--no-open" && op == "serve") {
      if (reader.has_inline_value()) {
        return std::unexpected(UsageError{"'--no-open' takes no value"});
      }
      parsed.open = false;
    } else if ((arg == "--json" && scan_or_probe) || (arg == "--cold" && op == "bench")) {
      if (reader.has_inline_value()) {
        return std::unexpected(UsageError{std::format("'{}' takes no value", arg)});
      }
      (arg == "--json" ? parsed.json : cold) = true;
    } else if (arg == "--timeout" || (arg == "--threads" && op != "probe") ||
               (arg == "--files" && op == "scan") || (arg == "--runs" && op == "bench")) {
      const auto count = reader.count();
      if (!count) return std::unexpected(UsageError{std::format("'{}' needs a number", arg)});
      if (arg == "--timeout") timeout = count;
      if (arg == "--threads") threads = count;
      if (arg == "--files") files = count;
      if (arg == "--runs") runs = *count;
    } else if (arg == "--port" && op == "serve") {
      port = reader.port();
      if (!port) return std::unexpected(UsageError{"'--port' needs a number from 1 to 65535"});
    } else if (arg == "--public-url" && op == "serve") {
      const auto value = reader.value();
      const auto origin = value ? parse_web_origin(*value) : std::nullopt;
      if (!origin) {
        return std::unexpected(UsageError{"'--public-url' needs a URL: http://<host>[:<port>]"});
      }
      public_url = origin->origin;
    } else if (arg == "--no-cache" && op == "serve") {
      if (reader.has_inline_value()) {
        return std::unexpected(UsageError{"'--no-cache' takes no value"});
      }
      no_cache = true;
    } else if (arg == "--allow-delete" && op == "serve") {
      if (reader.has_inline_value()) {
        return std::unexpected(UsageError{"'--allow-delete' takes no value"});
      }
      allow_delete = true;
    } else if (arg == "--token-file" && op == "serve") {
      const auto value = reader.value();
      if (!value || value->empty())
        return std::unexpected(UsageError{"'--token-file' needs a file"});
      parsed.token_file = std::filesystem::path(*value);
    } else if (arg == "--cross" && (op == "scan" || op == "serve")) {
      const auto value = reader.value();
      if (!value || value->empty()) {
        return std::unexpected(UsageError{"'--cross' needs a directory"});
      }
      if (cross.size() == runner::kMaxCross) {
        return std::unexpected(
            UsageError{std::format("at most {} '--cross' options", runner::kMaxCross)});
      }
      cross.push_back(*value);
    } else if (arg == "--tool" && op == "bench") {
      const auto value = reader.value();
      if (!value) return std::unexpected(UsageError{"'--tool' needs a value"});
      tool = std::string(*value);
    } else if (arg.starts_with('-') || op == "probe" || path) {
      return std::unexpected(UsageError{std::format("unexpected argument '{}'", arg)});
    } else {
      path = arg;
    }
  }
  if (op == "probe") {
    parsed.request = runner::ProbeRequest{};
  } else {
    if (!path) return std::unexpected(UsageError{"missing <PATH>"});
    // No existence check: the runner reports a bad path itself.
    std::error_code error;
    const auto absolute = std::filesystem::absolute(*path, error);
    if (error) {
      return std::unexpected(
          UsageError{std::format("cannot use {}: {}", *path, error_message(error))});
    }
    std::vector<std::filesystem::path> cross_paths;
    for (const std::string_view given : cross) cross_paths.push_back(cross_target(absolute, given));
    if (op == "scan") {
      parsed.request = runner::ScanRequest{
          .path = absolute, .files = files, .threads = threads, .cross = std::move(cross_paths)};
      parsed.limit = std::chrono::hours(1);
    } else if (op == "serve") {
      parsed.request = runner::ServeRequest{.path = absolute,
                                            .client_pid = os::process_id(),
                                            .threads = threads,
                                            .port = port,
                                            .public_url = public_url,
                                            .allow_delete = allow_delete,
                                            .no_cache = no_cache,
                                            .cross = std::move(cross_paths)};
    } else {
      if (cold && !tool) return std::unexpected(UsageError{"'--cold' needs '--tool'"});
      parsed.request = runner::BenchRequest{
          .path = absolute, .runs = runs, .cold = cold, .tool = tool, .threads = threads};
      parsed.limit = std::chrono::hours(6);
    }
  }
  if (timeout) parsed.limit = std::chrono::seconds(*timeout);
  return parsed;
}

std::string access_line(const Response& r) {
  const std::string_view state =
      !r.full_disk_access ? "unknown" : (*r.full_disk_access ? "present" : "NOT present");
  return std::format("Full Disk Access of the runner: {}", state);
}

std::string_view yes_no(bool value) { return value ? "yes" : "no"; }

std::expected<void, std::string> print_response(const RunnerArgs& args, const Response& r) {
  if (args.json) {
    std::print("{}\n", runner::response_json(r));
    return {};
  }
  if (std::holds_alternative<runner::ProbeRequest>(args.request)) {
    std::print("{}\n", access_line(r));
    if (r.access) {
      std::print("  runner can list {}: {}\n", r.access->protected_dir.string(),
                 yes_no(r.access->runner_can_list));
      std::print("  child du can read it: {}\n", yes_no(r.access->child_du_can_read));
    }
    std::print("Runner {} ({})\n", r.runner_version, r.runner_commit);
  } else if (std::holds_alternative<runner::ScanRequest>(args.request)) {
    if (r.scan) {
      for (const std::string& warning : r.scan->warnings) {
        std::print(stderr, "maior: {}\n", warning);
      }
      std::print("{}", format_text(*r.scan));
    }
    std::print("{}\n", access_line(r));
  } else if (r.bench) {
    std::ifstream in(r.bench->report_file, std::ios::binary);
    if (!in) return std::unexpected(std::format("cannot read {}", r.bench->report_file.string()));
    std::stringstream text;
    text << in.rdbuf();
    std::print("{}\nReport: {}\n", text.str(), r.bench->report_file.string());
  }
  return {};
}

// The runner keeps the server alive until this process ends, so Ctrl-C here is all it takes.
int serve_until_stopped(const RunnerArgs& args, const Response& response) {
  if (!response.serve) return 1;
  const runner::ServeResult& serve = *response.serve;
  const std::array pids{serve.pid};
  os::StopWatch stop_watch(pids);
  std::print("{}\n", serve.url);
  std::fflush(stdout);
  std::print(stderr, "{}\nmaior: the server runs in the runner (process {}); Ctrl-C stops it\n",
             access_line(response), serve.pid);
  if (args.open && !server::open_in_browser(serve.url)) {
    std::print(stderr, "maior: cannot open the browser; open the URL above\n");
  }
  const auto stop = stop_watch.wait();
  if (stop && stop->exited_pid == serve.pid) {
    std::print(stderr,
               "maior runner: the server stopped; see the log in "
               "~/.local/state/maior/runner/{}\n",
               runner::kLogFile);
    return 1;
  }
  (void)os::terminate(serve.pid);
  return 0;
}

}  // namespace

int run_runner_command(std::span<const std::string_view> args) {
  if (!args.empty() && (args.front() == "-h" || args.front() == "--help")) {
    std::print("{}", kUsage);
    return 0;
  }
  auto parsed = parse(args);
  if (!parsed) {
    if (parsed.error().message.empty()) {
      std::print("{}", kUsage);
      return 0;
    }
    std::print(stderr, "maior runner: {}\n\n{}", parsed.error().message, kUsage);
    return 2;
  }
  if (const auto* bench = std::get_if<runner::BenchRequest>(&parsed->request);
      bench && bench->tool) {
    if (const auto tool = runner::parse_tool(*bench->tool); !tool) {
      std::print(stderr, "maior runner: {}\n", tool.error());
      return 1;
    }
  }
  if (parsed->token_file) {
    const auto token = server::load_or_create_token(*parsed->token_file);
    if (!token) {
      std::print(stderr, "maior runner: {}\n", token.error());
      return 1;
    }
    std::get<runner::ServeRequest>(parsed->request).token = *token;
  }
  const auto paths = runner::paths_from_env();
  if (!paths) {
    std::print(stderr, "maior runner: {}\n", paths.error());
    return 1;
  }
  const auto response =
      runner::call(*paths, runner::Launcher::from_env(), parsed->request, parsed->limit);
  if (!response) {
    std::print(stderr, "maior runner: {}\n", response.error());
    return 1;
  }
  if (std::holds_alternative<runner::ServeRequest>(parsed->request)) {
    // It holds the token; the URL is all the client needs from it.
    std::error_code ignored;
    std::filesystem::remove(paths->state_file(runner::kResultFile), ignored);
    if (response->ok) return serve_until_stopped(*parsed, *response);
  }
  if (const auto printed = print_response(*parsed, *response); !printed) {
    std::print(stderr, "maior runner: {}\n", printed.error());
    return 1;
  }
  if (response->ok) return 0;
  std::print(stderr, "maior runner: the {} request failed: {}\n", response->op.value_or("unknown"),
             response->error.value_or("no message"));
  if (response->full_disk_access) std::print(stderr, "{}\n", access_line(*response));
  return 1;
}

}  // namespace maior::cli
