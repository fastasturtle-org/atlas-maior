#include "server/ssh_stream.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <condition_variable>
#include <deque>
#include <format>
#include <istream>
#include <mutex>
#include <thread>
#include <utility>

#include "api/api.h"
#include "removal/channel.h"
#include "server/map_server.h"
#include "util/json.h"
#include "util/json_value.h"

namespace maior::server {
namespace {

constexpr std::string_view kCall = "maior-call ";
constexpr std::string_view kReply = "maior-reply ";

bool allowed(std::string_view route, const api::Request& request) {
  if (route == "groups" || route == "reveal" || route.starts_with("sources") ||
      route.starts_with("ssh/") || request.param("token") || request.param("confirm") ||
      request.param("allow_delete") || !remote_target(route, request.params))
    return false;
  const std::string path = std::format("/api/v1/{}", route);
  return std::ranges::any_of(api::Api::routes(), [&](const auto& known) {
    return known.path == path && known.method == request.method;
  });
}

struct Call {
  std::uint64_t id;
  api::Request request;
};

struct Workers {
  removal::ChannelConfirmation* channel;
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<Call> calls;
  bool closing = false;
  std::array<std::jthread, 4> threads;  // Joins before the queue and its mutex are destroyed.

  // Wake all workers before joining any of them, including on partial startup or a read error.
  ~Workers() {
    {
      const std::lock_guard lock(mutex);
      closing = true;
    }
    changed.notify_all();
    if (channel) channel->input({});
  }

  bool enqueue(Call call) {
    const std::lock_guard lock(mutex);
    if (calls.size() == stream::kMaxPending) return false;
    calls.push_back(std::move(call));
    changed.notify_one();
    return true;
  }

  std::optional<Call> next() {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return closing || !calls.empty(); });
    if (closing) return std::nullopt;
    auto call = std::move(calls.front());
    calls.pop_front();
    return call;
  }
};

std::optional<Call> read_call(std::string_view line) {
  if (!line.starts_with(kCall)) return std::nullopt;
  const auto json = parse_json(line.substr(kCall.size()));
  if (!json || !json->object() || json->object()->size() != 4) return std::nullopt;
  JsonFields fields(&*json);
  Call call{.id = fields.count("id")};
  call.request.method = fields.text("method");
  const auto route = fields.text("route");
  const auto* params = fields.get("params");
  if (!fields.ok() || !params->array()) return std::nullopt;
  for (const auto& entry : *params->array()) {
    const auto* pair = entry.array();
    if (!pair || pair->size() != 2 || !(*pair)[0].string() || !(*pair)[1].string())
      return std::nullopt;
    call.request.params.emplace_back(*(*pair)[0].string(), *(*pair)[1].string());
  }
  if (!allowed(route, call.request)) return std::nullopt;
  call.request.path = std::format("/api/v1/{}", route);
  return call;
}

std::string response(std::uint64_t id, const api::Response& answer) {
  if (answer.body.size() > stream::kMaxBody ||
      answer.body.find_first_of("\r\n") != std::string::npos ||
      (!answer.body.empty() && !answer.content_type.starts_with("application/json")))
    return "maior-error";
  std::string_view retry = "-";
  for (const auto& [key, value] : answer.headers)
    if (key == "Retry-After") retry = value;
  return std::format("{}{} {} {} {}", kReply, id, answer.status, retry, answer.body);
}

template <class Number>
bool take_number(std::string_view& text, Number& number) {
  const auto end = text.find(' ');
  if (end == std::string_view::npos || end == 0) return false;
  const auto result = std::from_chars(text.data(), text.data() + end, number);
  if (result.ec != std::errc{} || result.ptr != text.data() + end) return false;
  text.remove_prefix(end + 1);
  return true;
}

bool valid_hello(std::string_view line) {
  if (!line.starts_with(stream::kHello)) return false;
  line.remove_prefix(stream::kHello.size());
  return line.size() == 64 && line.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool valid_answer(std::string_view line) {
  if (!line.starts_with("confirm ")) return false;
  line.remove_prefix(8);
  return removal::channel_id(line.substr(0, 16)) &&
         (line.substr(16) == " remove" || line.substr(16) == " keep");
}

}  // namespace

std::string stream::greeting(std::string_view nonce, bool allow_delete) {
  return std::format("{}{} {}", kReady, nonce, allow_delete ? "delete" : "read");
}

std::optional<std::string> stream::call(std::uint64_t id, std::string_view route,
                                        const api::Request& request) {
  if (!allowed(route, request)) return std::nullopt;
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_object();
  w.key("id");
  w.integer(id);
  w.key("method");
  w.string(request.method);
  w.key("route");
  w.string(route);
  w.key("params");
  w.begin_array();
  for (const auto& [name, value] : request.params) {
    w.begin_array();
    w.string(name);
    w.string(value);
    w.end_array();
  }
  w.end_array();
  w.end_object();
  if (kCall.size() + w.text().size() > kMaxRequest) return std::nullopt;
  return std::string(kCall) + w.text();
}

std::optional<stream::Reply> stream::reply(std::string_view line) {
  if (!line.starts_with(kReply) || line.size() > kMaxReply) return std::nullopt;
  line.remove_prefix(kReply.size());
  Reply result{};
  auto& answer = result.answer;
  if (!take_number(line, result.id) || !take_number(line, answer.status) || answer.status < 200 ||
      answer.status >= 600)
    return std::nullopt;
  if (line.starts_with("- ")) {
    line.remove_prefix(2);
  } else {
    std::uint32_t seconds = 0;
    if (!take_number(line, seconds)) return std::nullopt;
    answer.retry_after = std::to_string(seconds);
  }
  if (line.size() > kMaxBody) return std::nullopt;
  if (answer.status == 204) {
    if (!line.empty()) return std::nullopt;
  } else {
    if (!parse_json(line)) return std::nullopt;
    answer.body = line;
    answer.content_type = "application/json";
  }
  return result;
}

int serve_ssh_stream(MapServerOptions options, std::istream& source,
                     std::function<void(std::string_view)> send, WorkerLauncher launch) {
  std::array<char, stream::kMaxRequest + 2> buffer{};
  const auto read = [&]() -> std::string_view {
    if (!source.getline(buffer.data(), buffer.size()) || source.eof()) return {};
    std::string_view text(buffer.data(), static_cast<std::size_t>(source.gcount() - 1));
    if (text.ends_with('\r')) text.remove_suffix(1);
    return text.size() <= stream::kMaxRequest ? text : std::string_view{};
  };
  const auto hello = read();
  if (!valid_hello(hello)) return 2;

  // A delete starts a worker that may ask before the API handler returns. Publish its accepted
  // request id and response first, then its question. No other request can arm the channel.
  std::mutex consent;
  std::uint64_t accepted = 0;
  std::shared_ptr<removal::ChannelConfirmation> channel;
  if (options.deletion) {
    channel = std::make_shared<removal::ChannelConfirmation>([&](std::string_view line) {
      const std::lock_guard lock(consent);
      send(std::format("maior-event {} {}", accepted, line));
    });
    options.deletion->confirmation = channel;
    options.deletion->remote_confirmation = true;
  }

  Service service(std::move(options.root), std::move(options.scan), nullptr,
                  std::move(options.volume), std::move(options.deletion),
                  std::move(options.estimates), std::move(options.rules), std::move(options.cache));
  // The host-side API still checks access. Its private credentials never leave this process.
  const std::string token = api::make_token();
  const api::Api api(service, {.token = token}, options.assets);
  service.start_initial_scan();

  Workers workers{.channel = channel.get()};
  const auto serve = [&](std::stop_token) {
    while (auto call = workers.next()) {
      auto& request = call->request;
      request.host = "127.0.0.1:0";
      request.token = token;
      std::unique_lock gate(consent, std::defer_lock);
      if (request.method == "POST" &&
          (request.path == "/api/v1/delete" || request.path == "/api/v1/set/delete"))
        gate.lock();
      const auto answer = api.handle(request);
      if (gate.owns_lock() && answer.status == 202) accepted = call->id;
      send(response(call->id, answer));
    }
  };
  for (auto& worker : workers.threads) worker = start_worker(launch, serve);
  send(stream::greeting(hello.substr(stream::kHello.size()), channel != nullptr));

  std::uint64_t last = 0;
  while (true) {
    const auto line = read();
    if (line.empty()) break;
    if (channel && valid_answer(line)) {
      channel->input(std::string(line) + '\n');
      continue;
    }
    auto call = read_call(line);
    if (!call || call->id <= last) break;
    last = call->id;
    if (!workers.enqueue(std::move(*call))) break;
  }
  return source.eof() && source.gcount() == 0 ? 0 : 2;
}

}  // namespace maior::server
