#include <algorithm>
#include <array>
#include <deque>
#include <format>
#include <future>
#include <iterator>
#include <unordered_map>

#include "api/access.h"
#include "removal/channel.h"
#include "removal/confirm_relay.h"
#include "removal/question_json.h"
#include "scan/os.h"
#include "server/ssh_stream.h"
#include "server/ssh_tunnel.h"
#include "ssh/remote_command.h"
#include "util/json_value.h"

namespace maior::server {
namespace {

using namespace std::chrono_literals;
using Answer = std::expected<http::SocketAnswer, http::SocketError>;

constexpr std::size_t kMaxBanner = 64 * 1024;

enum class Consent { none, item, set };

struct Pending {
  Consent consent = Consent::none;
  std::optional<http::SocketAnswer> answer;
};

bool valid_status(const Answer& answer, bool allow_delete) {
  if (!answer || answer->status != 200) return false;
  const auto json = parse_json(answer->body);
  if (!json) return false;
  JsonFields fields(&*json);
  const auto state = fields.text("state");
  return (state == "scanning" || state == "ready" || state == "failed" || state == "cancelled") &&
         !fields.text("root_path").empty() && fields.boolean("delete_enabled") == allow_delete &&
         !fields.boolean("ssh_sources") && fields.ok();
}

// One generation, never shared across reconnects. Endpoint copies can outlive the SSH process,
// but do not retain its handles or carry pending calls into a new session.
class Connection {
 public:
  explicit Connection(bool allow_delete) : allow_delete_(allow_delete) {}

  void close(http::SocketError error = http::SocketError::down) {
    const std::lock_guard lock(mutex_);
    if (!closed_) error_ = error;
    fail(TunnelProblem::unreachable);
  }

  TunnelProblem wait() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return closed_; });
    return reason_;
  }

  bool handshake(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    outgoing_.push_back(std::string(stream::kHello) + nonce_);
    changed_.notify_all();
    if (!changed_.wait_for(lock, timeout, [&] { return greeted_ || closed_; }))
      fail(TunnelProblem::timeout);
    return !closed_;
  }

  Answer request(std::string_view route, const api::Request& request,
                 std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    if (closed_ || pending_.size() >= stream::kMaxPending)
      return std::unexpected(http::SocketError::down);
    const auto id = ++next_;
    auto line = stream::call(id, route, request);
    if (!line) return std::unexpected(http::SocketError::bad_answer);
    Pending pending;
    if (allow_delete_ && request.method == "POST") {
      if (route == "delete") pending.consent = Consent::item;
      if (route == "set/delete") pending.consent = Consent::set;
    }
    pending_.emplace(id, &pending);
    outgoing_.push_back(std::move(*line));
    changed_.notify_all();
    if (!changed_.wait_for(lock, timeout, [&] { return closed_ || pending.answer; }))
      fail(TunnelProblem::timeout);
    pending_.erase(id);
    if (pending.answer) return std::move(*pending.answer);
    return std::unexpected(reason_ == TunnelProblem::timeout ? http::SocketError::timeout : error_);
  }

  void write(Fd input) {
    while (true) {
      std::unique_lock lock(mutex_);
      changed_.wait(lock, [&] { return closed_ || !outgoing_.empty(); });
      if (closed_) return;
      std::string line = std::move(outgoing_.front());
      outgoing_.pop_front();
      lock.unlock();
      line += '\n';
      if (!os::write_all(input, line)) {
        close();
        return;
      }
    }
  }

  void read(const Fd& output, std::stop_token stop, const TunnelOptions& options) {
    removal::ConfirmRelay relay(options.host, options.confirmation,
                                [this](std::string_view line) { answer_question(line); });
    std::array<char, 16384> bytes{};
    std::string line;
    std::size_t banner = 0;
    while (!stop.stop_requested()) {
      const auto count = os::read_some(output, bytes, stop);
      if (!count || !*count) break;
      std::string_view piece(bytes.data(), *count);
      while (!piece.empty()) {
        const auto end = piece.find('\n');
        line.append(piece.substr(0, end));
        if (line.size() > (greeted_ ? stream::kMaxReply : kMaxBanner)) {
          close(http::SocketError::bad_answer);
          return;
        }
        if (end == std::string_view::npos) break;
        piece.remove_prefix(end + 1);
        if (line.ends_with('\r')) line.pop_back();
        if (!receive(line, relay, banner)) {
          close(http::SocketError::bad_answer);
          return;
        }
        line.clear();
      }
    }
    close();
  }

 private:
  void fail(TunnelProblem reason) {
    if (closed_) return;
    closed_ = true;
    reason_ = reason;
    outgoing_.clear();
    changed_.notify_all();
  }

  bool receive(std::string_view line, removal::ConfirmRelay& relay, std::size_t& banner) {
    if (!greeted_) {
      if (!line.starts_with("maior-")) {
        banner += line.size() + 1;
        return banner <= kMaxBanner;
      }
      const std::lock_guard lock(mutex_);
      if (line != stream::greeting(nonce_, allow_delete_)) {
        if (line.starts_with("maior-ready/") && !line.starts_with(stream::kReady))
          fail(TunnelProblem::version);
        return false;
      }
      greeted_ = true;
      changed_.notify_all();
      return true;
    }
    if (line.starts_with("maior-event ")) return event(line, relay);
    auto reply = stream::reply(line);
    if (!reply) return false;
    const std::lock_guard lock(mutex_);
    const auto found = pending_.find(reply->id);
    if (closed_ || found == pending_.end() || found->second->answer) return false;
    auto& pending = *found->second;
    if (pending.consent != Consent::none && reply->answer.status == 202) {
      const auto accepted = parse_json(reply->answer.body);
      if (expected_ != Consent::none || !accepted || !JsonFields(&*accepted).boolean("started"))
        return false;
      expected_ = pending.consent;
      event_prefix_ = std::format("maior-event {} ", reply->id);
    }
    pending.answer = std::move(reply->answer);
    changed_.notify_all();
    return true;
  }

  // The host may ask once, for the matching accepted delete only. Input supplied by the
  // browser always lives inside an encoded request and cannot enter this path.
  bool event(std::string_view line, removal::ConfirmRelay& relay) {
    std::unique_lock lock(mutex_);
    if (closed_ || expected_ == Consent::none || !line.starts_with(event_prefix_)) return false;
    line.remove_prefix(event_prefix_.size());
    constexpr std::string_view kAsk = "maior-confirm ";
    constexpr std::string_view kEnd = "maior-confirm-end ";
    if (line.starts_with(kEnd)) {
      if (question_.empty() || line.substr(kEnd.size()) != question_) return false;
      question_.clear();
      expected_ = Consent::none;
    } else {
      if (!question_.empty() || line.size() > removal::kChannelLineLimit || !line.starts_with(kAsk))
        return false;
      const auto rest = line.substr(kAsk.size());
      const auto space = rest.find(' ');
      if (space != 16 || !removal::channel_id(rest.substr(0, space))) return false;
      const auto question = removal::parse_question(rest.substr(space + 1));
      if (!question ||
          std::holds_alternative<removal::SetQuestion>(*question) != (expected_ == Consent::set))
        return false;
      question_ = rest.substr(0, space);
    }
    lock.unlock();
    return relay.handle_line(line);
  }

  void answer_question(std::string_view line) {
    const std::lock_guard lock(mutex_);
    if (closed_ || question_.empty() || !line.starts_with("confirm " + question_ + " ")) return;
    if (line.ends_with(" remove")) {
      question_.clear();
      expected_ = Consent::none;
    }
    outgoing_.emplace_back(line);
    changed_.notify_all();
  }

  const std::string nonce_ = api::make_token();
  const bool allow_delete_;
  std::mutex mutex_;
  std::condition_variable changed_;
  bool greeted_ = false;
  bool closed_ = false;
  TunnelProblem reason_ = TunnelProblem::unreachable;
  http::SocketError error_ = http::SocketError::down;
  std::uint64_t next_ = 0;
  std::unordered_map<std::uint64_t, Pending*> pending_;
  std::deque<std::string> outgoing_;
  Consent expected_ = Consent::none;
  std::string event_prefix_;
  std::string question_;
};

// Child diagnostics never reach the client, the server log or a file. Keep only the categories
// that have a specific recovery step and enough tail to match a split message.
TunnelProblem diagnostics(const Fd& fd, std::stop_token stop) {
  std::array<char, 4096> chunk{};
  std::string text;
  TunnelProblem problem = TunnelProblem::unreachable;
  while (!stop.stop_requested()) {
    const auto count = os::read_some(fd, chunk, stop);
    if (!count || !*count) break;
    text.append(chunk.data(), *count);
    if (text.contains("Host key verification failed") ||
        text.contains("REMOTE HOST IDENTIFICATION HAS CHANGED"))
      problem = TunnelProblem::host_key;
    else if (text.contains("Permission denied") && problem != TunnelProblem::host_key)
      problem = TunnelProblem::auth;
    else if (text.contains("--ssh-stdio") && problem == TunnelProblem::unreachable)
      problem = TunnelProblem::version;
    if (text.size() > 128) text.erase(0, text.size() - 128);
  }
  return problem;
}

}  // namespace

TunnelEnd Tunnel::connect_stream(std::stop_token stop) {
  std::vector<std::string> argv{options_.ssh};
  std::ranges::move(ssh_arguments(options_, 0), std::back_inserter(argv));
  auto child = os::start_ssh_process(argv);
  if (!child && (options_.ssh.empty() || child.error() == std::errc::no_such_file_or_directory))
    return {.problem = TunnelProblem::client_missing};
  if (!child)
    return {.problem = TunnelProblem::unreachable,
            .detail = "Could not start the Windows OpenSSH client."};

  const auto connection = std::make_shared<Connection>(options_.allow_delete);
  const std::stop_callback stopped(stop, [&] { connection->close(); });
  std::promise<TunnelProblem> diagnostic;
  auto result = diagnostic.get_future();
  std::jthread writer, reader, errors, waiter;
  // Partial construction must wake the writer and release blocked pipe I/O before joining.
  struct Shutdown {
    Connection& connection;
    Fd& job;
    ~Shutdown() {
      connection.close();
      job = Fd{};
    }
  } shutdown{*connection, child->job};
  writer = std::jthread(
      [&, input = std::move(child->input)]() mutable { connection->write(std::move(input)); });
  reader = std::jthread(
      [&](std::stop_token ending) { connection->read(child->output, ending, options_); });
  errors = std::jthread([&](std::stop_token ending) {
    diagnostic.set_value(diagnostics(child->diagnostics, ending));
  });
  // A proxy can keep pipes open after the SSH process has exited.
  waiter = std::jthread([&](std::stop_token ending) {
    while (!ending.stop_requested()) {
      if (os::ssh_exit(child->process, 25ms)) {
        connection->close();
        return;
      }
    }
  });

  bool ready = false;
  if (connection->handshake(options_.times.url)) {
    set(TunnelState::checking);
    auto answer = connection->request("status", {.method = "GET"}, options_.times.url);
    if (valid_status(answer, options_.allow_delete)) {
      TunnelEndpoint endpoint;
      endpoint.forward = [connection, timeout = options_.times.request](
                             std::string_view route, const api::Request& request) {
        return connection->request(route, request, timeout);
      };
      {
        const std::lock_guard lock(mutex_);
        endpoint_ = std::move(endpoint);
        status_ = TunnelStatus{.state = TunnelState::ready};
      }
      ready = true;
      if (options_.log) options_.log(std::format("{}: connected", options_.host));
    } else {
      connection->close();
    }
  }

  auto problem = connection->wait();
  {
    const std::lock_guard lock(mutex_);
    endpoint_.reset();
    status_ = TunnelStatus{};
  }
  reader.request_stop();
  waiter.request_stop();
  // Closing the job first on a timeout also releases a writer stuck on a full pipe.
  auto code =
      os::ssh_exit(child->process, problem == TunnelProblem::timeout ? 0ms : options_.times.stop);
  child->job = Fd{};
  if (!code) code = os::ssh_exit(child->process, options_.times.kill);
  if (result.wait_for(options_.times.kill) != std::future_status::ready) errors.request_stop();
  const auto error = result.get();
  if (stop.stop_requested()) return {.stopped = true};
  if (ready) return {.was_ready = true, .problem = TunnelProblem::dropped};
  if (problem == TunnelProblem::unreachable) {
    if (code == ssh::kRemoteMissing || code == ssh::kRemoteBroken)
      problem = TunnelProblem::missing;
    else if (code == ssh::kRemoteOtherVersion)
      problem = TunnelProblem::version;
    else
      problem = error;
  }
  if (problem == TunnelProblem::missing || problem == TunnelProblem::version)
    return {.problem = problem};
  return {
      .problem = problem,
      .detail = std::format(
          "Could not reach {}. Check the host name, network and SSH settings, then connect again.",
          options_.host)};
}

}  // namespace maior::server
