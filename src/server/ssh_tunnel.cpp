#include "server/ssh_tunnel.h"

#include <algorithm>
#include <expected>
#include <format>
#include <iterator>
#include <random>
#include <system_error>

#include "http/unix_client.h"
#include "removal/confirm_relay.h"
#include "scan/os.h"
#include "ssh/remote_command.h"

namespace maior::server {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kAttempts = 5;
constexpr std::chrono::milliseconds kCheckTimeout{2'000};
constexpr std::size_t kMaxMessage = 300;

// The input of ssh: the answers of the dialog go there, and closing it stops the server on the
// host.
class InputPipe {
 public:
  void set(Fd fd) {
    const std::lock_guard lock(mutex_);
    fd_ = std::move(fd);
  }
  void write_line(std::string_view line) {
    const std::lock_guard lock(mutex_);
    if (fd_.get() != -1) (void)os::write_all(fd_, std::string(line) + '\n');
  }
  void close() {
    const std::lock_guard lock(mutex_);
    fd_ = Fd();
  }

 private:
  std::mutex mutex_;
  Fd fd_;
};

bool named(TunnelProblem problem) {
  return problem == TunnelProblem::client_missing || problem == TunnelProblem::missing ||
         problem == TunnelProblem::version || problem == TunnelProblem::auth ||
         problem == TunnelProblem::host_key;
}

std::string short_text(std::string text) {
  if (text.size() > kMaxMessage) {
    text.resize(kMaxMessage);
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
      text.pop_back();
    }
    if (!text.empty() && static_cast<unsigned char>(text.back()) >= 0xC0) text.pop_back();
    text += "…";
  }
  return text;
}

}  // namespace

struct TunnelAttempt {
  TunnelAttempt(const TunnelOptions& options, std::uint16_t port)
      : options(options), port(port), origin(std::format("http://127.0.0.1:{}", port)) {}
  TunnelAttempt(const TunnelAttempt&) = delete;
  TunnelAttempt& operator=(const TunnelAttempt&) = delete;
  ~TunnelAttempt() { shutdown(false); }

  std::expected<void, std::error_code> start() {
    std::vector<std::string> argv{options.ssh};
    std::ranges::move(ssh_arguments(options, port), std::back_inserter(argv));
    auto child = os::spawn(argv, os::Output::capture, os::Output::capture, os::Input::pipe);
    if (!child) return std::unexpected(child.error());
    pid = child->pid;
    input.set(std::move(child->input));
    relay = std::make_unique<removal::ConfirmRelay>(
        options.host, options.confirmation,
        [this](std::string_view line) { input.write_line(line); });
    reader = std::thread(
        [this, output = std::move(child->output)] { read_lines(output, reader_stop.get_token()); });
    waiter = std::thread([this] { wait(); });
    return {};
  }

  // The relay goes first, then the input: the server on the host ends with its input, and ssh
  // with it.
  void shutdown(bool now) {
    if (pid == 0 || shut) return;
    shut = true;
    {
      const std::lock_guard lock(relay_mutex);
      relay.reset();
    }
    input.close();
    if (waiter.joinable()) {
      std::unique_lock lock(mutex);
      const auto grace = now ? std::chrono::milliseconds::zero() : options.times.stop;
      ssh::stop_child(pid, grace, options.times.kill, [&](auto timeout) {
        return changed.wait_for(lock, timeout, [this] { return exited; });
      });
      lock.unlock();
      waiter.join();
    } else {
      // Starting a reader or the waiter failed after spawn. We still own this child.
      ssh::stop_child(pid, std::chrono::milliseconds::zero(), options.times.kill,
                      [&](auto timeout) { return os::child_exited(pid, timeout); });
      (void)os::wait_child(pid);
    }
    if (reader.joinable()) {
      // A process that ssh left behind may hold the output open.
      std::unique_lock lock(mutex);
      changed.wait_for(lock, options.times.kill, [this] { return output_done; });
      lock.unlock();
      reader_stop.request_stop();
      reader.join();
    }
  }

  void wait() {
    const auto status = os::wait_child(pid);
    {
      const std::lock_guard lock(mutex);
      exited = true;
      if (status) exit_code = status->code;
    }
    changed.notify_all();
    // A process that ssh left behind (a fake host) ends with its input too.
    input.close();
  }

  void read_lines(const Fd& output, std::stop_token stop) {
    ssh::read_lines(output, stop, [this](std::string_view text) { line(text); });
    {
      const std::lock_guard lock(mutex);
      output_done = true;
    }
    changed.notify_all();
  }

  void line(std::string_view text) {
    if (text.ends_with('\r')) text.remove_suffix(1);
    bool server_runs = false;
    {
      const std::lock_guard lock(mutex);
      server_runs = url;
      if (!url) {
        if (const auto found = ssh::server_url_token(text, origin)) {
          token = *found;
          url = true;
          changed.notify_all();
          return;
        }
        if (text.contains("the port is in use")) port_busy = true;
        if (text.contains("Permission denied")) denied = true;
        if (text.contains("Host key verification failed")) host_key = true;
      } else if (text.contains(token)) {
        return;
      }
    }
    if (server_runs) {
      const std::lock_guard lock(relay_mutex);
      if (relay && relay->handle_line(text)) return;
    }
    const std::string shown = ssh::terminal_text(text);
    if (shown.empty()) return;
    {
      const std::lock_guard lock(mutex);
      last_line = shown;
    }
    if (options.log) options.log(std::format("{}: {}", options.host, shown));
  }

  const TunnelOptions& options;
  const std::uint16_t port;
  const std::string origin;
  int pid = 0;
  bool shut = false;
  InputPipe input;

  std::mutex mutex;
  std::condition_variable_any changed;
  bool url = false;
  std::string token;
  bool port_busy = false;
  bool denied = false;
  bool host_key = false;
  bool exited = false;
  bool output_done = false;
  std::optional<int> exit_code;
  std::string last_line;

  std::mutex relay_mutex;
  std::unique_ptr<removal::ConfirmRelay> relay;
  std::stop_source reader_stop;
  std::thread reader;
  std::thread waiter;
};

std::string_view tunnel_state_name(TunnelState state) {
  switch (state) {
    case TunnelState::connecting:
      return "connecting";
    case TunnelState::installing:
      return "installing";
    case TunnelState::checking:
      return "checking";
    case TunnelState::ready:
      return "ready";
    case TunnelState::failed:
      return "failed";
  }
  return "failed";
}

std::optional<std::string_view> tunnel_problem_name(TunnelProblem problem) {
  switch (problem) {
    case TunnelProblem::none:
      return std::nullopt;
    case TunnelProblem::client_missing:
      return "client_missing";
    case TunnelProblem::missing:
      return "missing";
    case TunnelProblem::version:
      return "version";
    case TunnelProblem::auth:
      return "auth";
    case TunnelProblem::host_key:
      return "host_key";
    case TunnelProblem::unreachable:
      return "unreachable";
    case TunnelProblem::timeout:
      return "timeout";
    case TunnelProblem::dropped:
      return "dropped";
  }
  return std::nullopt;
}

std::vector<std::string> ssh_arguments(const TunnelOptions& options, std::uint16_t remote_port) {
  std::vector<std::string> args{"-T"};
  for (const char* option : {
           // Keys and an agent only: a prompt for a password or a new host key has nobody to
           // answer it.
           "BatchMode=yes",
           "StrictHostKeyChecking=yes",
           "ConnectTimeout=10",
           "ServerAliveInterval=15",
           "ServerAliveCountMax=3",
           "ExitOnForwardFailure=yes",
           // A shared master connection could outlive the source and keep its output open.
           "ControlPath=none",
           "ForwardAgent=no",
           "ForwardX11=no",
           "PermitLocalCommand=no",
       }) {
    args.emplace_back("-o");
    args.emplace_back(option);
  }
  if constexpr (os::kFeatures.ssh_stream) {
    for (const char* option : {"ClearAllForwardings=yes", "ControlMaster=no", "ControlPersist=no",
                               "UpdateHostKeys=no", "AddKeysToAgent=no"}) {
      args.emplace_back("-o");
      args.emplace_back(option);
    }
  } else {
    args.emplace_back("-o");
    args.emplace_back("StreamLocalBindUnlink=yes");
    args.emplace_back("-L");
    args.push_back(std::format("{}:127.0.0.1:{}", options.socket.string(), remote_port));
  }
  args.emplace_back("--");
  args.push_back(options.host);
  args.push_back(ssh::remote_command({.port = remote_port,
                                      .stdio = os::kFeatures.ssh_stream,
                                      .allow_delete = options.allow_delete,
                                      .path = options.path},
                                     ssh::version_text()));
  return args;
}

Tunnel::Tunnel(TunnelOptions options) : options_(std::move(options)) { start(); }

Tunnel::~Tunnel() { close(); }

void Tunnel::start() {
  {
    const std::lock_guard lock(mutex_);
    status_ = TunnelStatus{};
    endpoint_.reset();
  }
  try {
    monitor_ = std::jthread([this](std::stop_token stop) {
      try {
        run(stop);
      } catch (...) {
        // A failed worker or installer must not unwind through the monitor thread.
        if (!stop.stop_requested())
          set(TunnelState::failed, TunnelProblem::unreachable,
              "The SSH session ended unexpectedly.");
      }
    });
  } catch (const std::system_error&) {
    set(TunnelState::failed, TunnelProblem::unreachable, "The SSH session could not start.");
  }
}

TunnelStatus Tunnel::status() const {
  const std::lock_guard lock(mutex_);
  return status_;
}

std::optional<TunnelEndpoint> Tunnel::endpoint() const {
  const std::lock_guard lock(mutex_);
  if (status_.state != TunnelState::ready) return std::nullopt;
  return endpoint_;
}

bool Tunnel::reconnect() {
  const std::lock_guard control(control_);
  if (closed_) return false;
  {
    const std::lock_guard lock(mutex_);
    if (waiting_) {
      retry_now_ = true;
      wake_.notify_all();
      return true;
    }
    if (status_.state != TunnelState::failed) return false;
  }
  // The monitor sets failed as its last step: it has ended or is about to.
  if (monitor_.joinable()) monitor_.join();
  start();
  return true;
}

void Tunnel::request_close() {
  const std::lock_guard control(control_);
  closed_ = true;
  monitor_.request_stop();
}

void Tunnel::close() {
  request_close();
  const std::lock_guard control(control_);
  if (!monitor_.joinable()) return;
  monitor_.join();
  {
    const std::lock_guard lock(mutex_);
    endpoint_.reset();
  }
  std::error_code ignored;
  if (!options_.socket.empty()) std::filesystem::remove(options_.socket, ignored);
}

void Tunnel::set(TunnelState state, TunnelProblem problem, std::string_view detail) {
  const std::string& host = options_.host;
  TunnelStatus next{.state = state, .problem = problem};
  switch (problem) {
    case TunnelProblem::none:
      break;
    case TunnelProblem::client_missing:
      next.message =
          "OpenSSH Client is missing on this computer. In Windows Settings, search for "
          "Optional features, add OpenSSH Client and connect again.";
      break;
    case TunnelProblem::missing:
    case TunnelProblem::version:
      next.message = detail.empty()
                         ? std::format("{} needs {}. No compatible copy could be started.", host,
                                       ssh::version_text())
                         : short_text(std::string(detail));
      break;
    case TunnelProblem::auth:
      next.message = std::format(
          "{} did not let maior in. The host must accept a key or an agent without a prompt "
          "for a password or a passphrase.",
          host);
      break;
    case TunnelProblem::host_key:
      if constexpr (os::kFeatures.ssh_stream) {
        next.message = std::format(
            "The key of {} is unknown or has changed. Check its fingerprint "
            "with the host owner before trusting it in a terminal. "
            "Run ssh -a {} and then connect again.",
            host, host);
        next.command = std::format("ssh -a {}", host);
        break;
      }
      next.message =
          std::format("The key of {} is not known. Connect once in a terminal: ssh {}", host, host);
      next.command = std::format("ssh {}", host);
      break;
    case TunnelProblem::unreachable:
      next.message = short_text(std::string(detail));
      break;
    case TunnelProblem::timeout:
      next.message =
          std::format("{} gave no answer in {} s.", host,
                      std::chrono::ceil<std::chrono::seconds>(options_.times.url).count());
      break;
    case TunnelProblem::dropped:
      next.message = std::format("The connection to {} ended.", host);
      break;
  }
  const std::lock_guard lock(mutex_);
  if (state == TunnelState::failed) endpoint_.reset();
  status_ = std::move(next);
}

void Tunnel::run(std::stop_token stop) {
  bool retrying = false;
  bool installed = false;
  std::size_t tries = 0;
  while (true) {
    TunnelEnd end = connect_once(stop);
    if (end.stopped || stop.stop_requested()) return;
    // Install only on an explicit Connect, before a server was ever ready. A dropped
    // session or a failed second launch must never trigger another transfer.
    if (!retrying && !installed && !end.was_ready && options_.install &&
        (end.problem == TunnelProblem::missing || end.problem == TunnelProblem::version)) {
      set(TunnelState::installing);
      auto result = options_.install(options_.ssh, options_.host, stop);
      if (stop.stop_requested()) return;
      if (!result) {
        set(TunnelState::failed, end.problem, result.error());
        return;
      }
      installed = true;
      set(TunnelState::connecting);
      continue;
    }
    if (end.was_ready) {
      retrying = true;
      tries = 0;
    } else if (!retrying) {
      set(TunnelState::failed, end.problem, end.detail);
      return;
    }
    if (tries == options_.times.retry.size()) {
      // A problem with a fix of its own is worth its text; else the connection has ended.
      if (named(end.problem)) {
        set(TunnelState::failed, end.problem, end.detail);
      } else {
        set(TunnelState::failed, TunnelProblem::dropped);
      }
      return;
    }
    const auto wait = options_.times.retry[tries];
    if (options_.log) {
      options_.log(std::format("{}: the connection ended; trying again in {} ms", options_.host,
                               wait.count()));
    }
    if (!wait_to_retry(wait, stop)) return;
    ++tries;
  }
}

bool Tunnel::wait_to_retry(std::chrono::milliseconds wait, std::stop_token stop) {
  std::unique_lock lock(mutex_);
  status_ = TunnelStatus{};
  endpoint_.reset();
  waiting_ = true;
  retry_now_ = false;
  wake_.wait_for(lock, stop, wait, [this] { return retry_now_; });
  waiting_ = false;
  return !stop.stop_requested();
}

TunnelEnd Tunnel::connect_once(std::stop_token stop) {
  if constexpr (os::kFeatures.ssh_stream) return connect_stream(stop);
  std::mt19937 random(std::random_device{}());
  std::uniform_int_distribution<int> ports(20'000, 32'767);
  for (int i = 0; i < kAttempts; ++i) {
    const auto port =
        options_.remote_port ? options_.remote_port() : static_cast<std::uint16_t>(ports(random));
    TunnelAttempt attempt(options_, port);
    if (auto end = connect(attempt, stop)) return std::move(*end);
  }
  return TunnelEnd{
      .problem = TunnelProblem::unreachable,
      .detail = std::format("{} tries found no free port on {}", kAttempts, options_.host)};
}

std::optional<TunnelEnd> Tunnel::connect(TunnelAttempt& attempt, std::stop_token stop) {
  if (const auto started = attempt.start(); !started) {
    return TunnelEnd{
        .problem = TunnelProblem::unreachable,
        .detail = std::format("cannot start {}: {}", options_.ssh, started.error().message())};
  }
  const auto url_deadline = Clock::now() + options_.times.url;
  {
    std::unique_lock lock(attempt.mutex);
    attempt.changed.wait_until(lock, stop, url_deadline,
                               [&] { return attempt.url || attempt.exited; });
  }
  if (stop.stop_requested()) {
    attempt.shutdown(false);
    return TunnelEnd{.stopped = true};
  }
  bool url = false;
  bool exited = false;
  {
    const std::lock_guard lock(attempt.mutex);
    url = attempt.url;
    exited = attempt.exited;
  }
  if (!url && !exited) {
    attempt.shutdown(true);
    return TunnelEnd{.problem = TunnelProblem::timeout};
  }
  if (!url) {
    // The reader ends with the output of ssh, so each line before the exit has been seen.
    attempt.shutdown(false);
    if (attempt.port_busy) return std::nullopt;
    const std::optional<int> code = attempt.exit_code;
    if (code == ssh::kRemoteMissing || code == ssh::kRemoteBroken) {
      return TunnelEnd{.problem = TunnelProblem::missing};
    }
    if (code == ssh::kRemoteOtherVersion) return TunnelEnd{.problem = TunnelProblem::version};
    if (attempt.host_key) return TunnelEnd{.problem = TunnelProblem::host_key};
    if (attempt.denied) return TunnelEnd{.problem = TunnelProblem::auth};
    return TunnelEnd{
        .problem = TunnelProblem::unreachable,
        .detail = !attempt.last_line.empty()
                      ? attempt.last_line
                      : std::format("ssh to {} ended with code {} before the server started",
                                    options_.host, code ? std::to_string(*code) : "none")};
  }

  TunnelEndpoint endpoint{.socket = options_.socket, .port = attempt.port};
  {
    const std::lock_guard lock(attempt.mutex);
    endpoint.token = attempt.token;
  }
  set(TunnelState::checking);
  const auto check_deadline = Clock::now() + options_.times.url;
  while (true) {
    const auto answer =
        http::socket_request(options_.socket, {.method = "GET",
                                               .target = "/api/v1/status",
                                               .host = std::format("127.0.0.1:{}", endpoint.port),
                                               .token = endpoint.token,
                                               .timeout = kCheckTimeout});
    if (answer && answer->status == 200) break;
    {
      std::unique_lock lock(attempt.mutex);
      exited = attempt.changed.wait_for(lock, stop, options_.times.check_pause,
                                        [&] { return attempt.exited; });
    }
    if (stop.stop_requested()) {
      attempt.shutdown(false);
      return TunnelEnd{.stopped = true};
    }
    if (exited) {
      attempt.shutdown(false);
      return TunnelEnd{
          .problem = TunnelProblem::unreachable,
          .detail = std::format("the server on {} ended before it answered", options_.host)};
    }
    if (Clock::now() >= check_deadline) {
      attempt.shutdown(true);
      return TunnelEnd{.problem = TunnelProblem::timeout};
    }
  }
  {
    const std::lock_guard lock(mutex_);
    endpoint_ = std::move(endpoint);
    status_ = TunnelStatus{.state = TunnelState::ready};
  }
  if (options_.log) options_.log(std::format("{}: connected", options_.host));
  {
    std::unique_lock lock(attempt.mutex);
    attempt.changed.wait(lock, stop, [&] { return attempt.exited; });
  }
  if (stop.stop_requested()) {
    attempt.shutdown(false);
    return TunnelEnd{.stopped = true};
  }
  {
    // A drop is always tried again.
    const std::lock_guard lock(mutex_);
    endpoint_.reset();
    status_ = TunnelStatus{};
  }
  attempt.shutdown(false);
  return TunnelEnd{.was_ready = true, .problem = TunnelProblem::dropped};
}

}  // namespace maior::server
