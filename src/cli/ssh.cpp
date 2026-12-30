#include "cli/ssh.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>
#include <print>
#include <random>
#include <thread>
#include <vector>

#include "cli/summary.h"
#include "removal/confirm_relay.h"
#include "removal/dialog.h"
#include "scan/os.h"

namespace maior::cli {
namespace {

constexpr int kRetry = -1;
constexpr int kAttempts = 5;
constexpr auto kStopWait = std::chrono::seconds(5);

// What the reader thread found in the output of ssh.
struct SshOutput {
  std::mutex mutex;
  std::condition_variable changed;
  bool done = false;
  bool url = false;
  bool port_busy = false;
  bool old_url = false;
};

// The input of ssh: the answers of the dialog go there, and closing it stops the server on the
// host. The dialog thread and the main thread both use it.
class SshInput {
 public:
  explicit SshInput(Fd fd) : fd_(std::move(fd)) {}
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

void handle_line(std::string_view line, const SshArgs& args, std::string_view origin,
                 SshOutput& found, removal::ConfirmRelay& relay, SshInput& input) {
  if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
  bool server_runs = false;
  bool first_url = false;
  {
    const std::lock_guard lock(found.mutex);
    server_runs = found.url;
    if (!found.url && line.starts_with(origin) &&
        line.substr(origin.size()).starts_with("/?token=")) {
      // Unreleased builds may have the same version but an incompatible startup URL.
      found.old_url = true;
      input.close();
      return;
    }
    if (!found.url && ssh::server_url_token(line, origin)) {
      found.url = true;
      first_url = true;
    } else if (!found.url && line.contains("the port is in use")) {
      found.port_busy = true;
      return;
    }
  }
  // The server speaks on the confirmation channel only after its URL.
  if (server_runs && relay.handle_line(line)) return;
  if (!first_url) {
    std::print(stderr, "{}\n", ssh::terminal_text(line));
    return;
  }
  // The URL goes first and alone on stdout, as from maior serve.
  std::print("{}\n", line);
  std::fflush(stdout);
  if (args.open && !os::open_url(std::string(line))) {
    std::print(stderr, "maior: cannot open the browser; open the URL above\n");
  }
}

void read_lines(Fd output, const SshArgs& args, std::string_view origin, SshOutput& found,
                removal::ConfirmRelay& relay, SshInput& input) {
  std::string pending;
  std::array<char, 4096> chunk{};
  while (true) {
    const auto count = os::read_some(output, chunk);
    if (!count || *count == 0) break;
    pending.append(chunk.data(), *count);
    std::size_t end = 0;
    while ((end = pending.find('\n')) != std::string::npos) {
      handle_line(std::string_view(pending).substr(0, end), args, origin, found, relay, input);
      pending.erase(0, end + 1);
    }
  }
  if (!pending.empty()) handle_line(pending, args, origin, found, relay, input);
  const std::lock_guard lock(found.mutex);
  found.done = true;
  found.changed.notify_all();
}

int attempt(const SshArgs& args, const std::string& ssh, std::uint16_t local_port,
            std::uint16_t remote_port, const std::string& origin) {
  const std::vector<std::string> argv{
      ssh,
      "-T",
      "-o",
      "ExitOnForwardFailure=yes",
      "-o",
      "ServerAliveInterval=15",
      "-o",
      "ServerAliveCountMax=3",
      // A shared master connection could outlive this command and keep its output open.
      "-o",
      "ControlPath=none",
      // The session may run for hours: the host must not get the use of the local keys meanwhile.
      "-o",
      "ForwardAgent=no",
      "-o",
      "ForwardX11=no",
      "-L",
      std::format("127.0.0.1:{}:127.0.0.1:{}", local_port, remote_port),
      "--",
      args.host,
      ssh_remote_command(args, remote_port, origin, version_text()),
  };
  auto child = os::spawn(argv, os::Output::capture, os::Output::capture, os::Input::pipe);
  if (!child) {
    std::print(stderr, "maior: cannot start {}: {}\n", ssh, error_message(child.error()));
    return 1;
  }
  const std::array pids{child->pid};
  os::StopWatch watch(pids);
  SshOutput found;
  SshInput input(std::move(child->input));
  // Without --allow-delete a question of the host gets no answer: its server has no delete.
  removal::ConfirmRelay relay(args.host, args.allow_delete ? removal::system_dialog() : nullptr,
                              [&input](std::string_view line) { input.write_line(line); });
  std::thread reader([&, output = std::move(child->output)]() mutable {
    read_lines(std::move(output), args, origin, found, relay, input);
  });
  const auto event = watch.wait();
  const bool stopped = !event || event->signal != 0;
  if (stopped) {
    // The end of its input stops the server on the host; ssh ends with it.
    input.close();
    std::unique_lock lock(found.mutex);
    if (!found.changed.wait_for(lock, kStopWait, [&] { return found.done; })) {
      (void)os::terminate(child->pid);
    }
  }
  reader.join();
  const auto status = os::wait_child(child->pid);
  if (!event) {
    std::print(stderr, "maior: {}\n", error_message(event.error()));
    return 1;
  }
  if (stopped) return 0;
  const int code = status && status->code ? *status->code : 1;
  // A server that ran ends here when ssh is stopped by a signal (Ctrl-C reaches both).
  if (found.url) return status && status->code ? *status->code : 0;
  if (found.old_url) {
    std::print(stderr, "maior: update the remote server with scripts/install-remote.sh {}\n",
               args.host);
    return 1;
  }
  if (found.port_busy) return kRetry;
  switch (code) {
    case kRemoteMissing:
      std::print(stderr,
                 "maior: no maior at ~/{} on {}; install it from the source folder with:\n"
                 "  scripts/install-remote.sh {}\n",
                 kRemoteBinary, args.host, args.host);
      return 1;
    case kRemoteBroken:
      std::print(stderr,
                 "maior: the maior on {} does not run; install it again with:\n"
                 "  scripts/install-remote.sh {}\n",
                 args.host, args.host);
      return 1;
    case kRemoteOtherVersion:
      std::print(stderr,
                 "maior: this is {}; install the same version on {} with:\n"
                 "  scripts/install-remote.sh {}\n",
                 version_text(), args.host, args.host);
      return 1;
    default:
      std::print(stderr, "maior: ssh to {} ended with code {} before the server started\n",
                 args.host, code);
      return 1;
  }
}

}  // namespace

std::string ssh_remote_command(const SshArgs& args, std::uint16_t remote_port,
                               std::string_view origin, std::string_view version) {
  return ssh::remote_command({.port = remote_port,
                              .public_url = std::string(origin),
                              .threads = args.threads,
                              .token_file = args.token_file,
                              .cross = args.cross,
                              .allow_delete = args.allow_delete,
                              .path = args.path},
                             version);
}

int run_ssh(const SshArgs& args) {
  if (args.allow_delete && !os::kFeatures.confirm_dialog) {
    std::print(stderr,
               "maior: --allow-delete is not possible on {}: delete needs a local confirmation "
               "dialog, and there is none yet\n",
               os::system_name());
    return 2;
  }
  // An answer to a host whose ssh has ended must not end this process.
  os::ignore_broken_pipe();
  std::uint16_t local_port = 0;
  if (args.port) {
    local_port = *args.port;
  } else {
    const auto free = os::free_local_port();
    if (!free) {
      std::print(stderr, "maior: no free local port: {}\n", error_message(free.error()));
      return 1;
    }
    local_port = *free;
  }
  const std::string origin = args.public_origin ? args.public_origin->origin
                                                : std::format("http://127.0.0.1:{}", local_port);
  const char* program = std::getenv("MAIOR_SSH");
  const std::string ssh = program != nullptr && *program != '\0' ? program : "ssh";
  std::mt19937 random(std::random_device{}());
  std::uniform_int_distribution<int> ports(20'000, 32'767);
  for (int i = 0; i < kAttempts; ++i) {
    const int result =
        attempt(args, ssh, local_port, static_cast<std::uint16_t>(ports(random)), origin);
    if (result != kRetry) return result;
  }
  std::print(stderr, "maior: {} tries found no free port on {}\n", kAttempts, args.host);
  return 1;
}

}  // namespace maior::cli
