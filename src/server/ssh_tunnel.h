#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "api/message.h"
#include "http/unix_client.h"
#include "removal/confirmation.h"
#include "ssh/child.h"
#include "util/worker.h"

namespace maior::server {

// Connecting starts SSH, checking waits for host status, ready serves requests.
enum class TunnelState { connecting, installing, checking, ready, failed };
enum class TunnelProblem {
  none,
  client_missing,
  missing,
  version,
  auth,
  host_key,
  unreachable,
  timeout,
  dropped
};

[[nodiscard]] std::string_view tunnel_state_name(TunnelState state);
// nullopt for none.
[[nodiscard]] std::optional<std::string_view> tunnel_problem_name(TunnelProblem problem);

struct TunnelTimes {
  std::chrono::milliseconds url{30'000};  // from the start of ssh to the URL line, and to ready
  std::chrono::milliseconds stop{ssh::kStopWait};  // after the input of ssh is closed, then SIGTERM
  // After SIGTERM, then SIGKILL; also how long the output may stay open after ssh has ended.
  std::chrono::milliseconds kill{ssh::kKillWait};
  std::chrono::milliseconds check_pause{100};
  std::chrono::milliseconds request{30'000};
  // The waits before each try after a drop.
  std::array<std::chrono::milliseconds, 3> retry{std::chrono::milliseconds(2'000),
                                                 std::chrono::milliseconds(4'000),
                                                 std::chrono::milliseconds(8'000)};
};

using HostInstaller = std::function<std::expected<void, std::string>(
    const std::string& ssh, const std::string& host, std::stop_token stop)>;

struct TunnelOptions {
  std::string host;  // checked (ssh/checks.h)
  std::string path;  // checked
  std::string ssh;   // the program
  std::filesystem::path socket;
  bool allow_delete = false;  // the server on the host gets --allow-delete --confirm-remote
  // Answers the questions of the host; null: they get no answer.
  std::shared_ptr<removal::Confirmation> confirmation;
  TunnelTimes times;
  std::function<std::uint16_t()> remote_port;  // null: random in 20000-32767
  std::function<void(std::string_view)> log;   // a line for the server log; null: none
  HostInstaller install;
  WorkerLauncher launch_monitor;
};

struct TunnelStatus {
  TunnelState state = TunnelState::connecting;
  TunnelProblem problem = TunnelProblem::none;
  std::string message;                 // empty without a problem
  std::optional<std::string> command;  // what the human can run to fix the problem
};

// Only while ready: what a request through the forward needs. The token stays in memory.
struct TunnelEndpoint {
  std::filesystem::path socket;
  std::uint16_t port = 0;
  std::string token;
  std::function<std::expected<http::SocketAnswer, http::SocketError>(std::string_view,
                                                                     const api::Request&)>
      forward;  // Private Windows stream, no socket or token.
};

// The arguments of ssh for one attempt (without the program).
[[nodiscard]] std::vector<std::string> ssh_arguments(const TunnelOptions& options,
                                                     std::uint16_t remote_port);

struct TunnelAttempt;

// How one ssh child ended.
struct TunnelEnd {
  bool stopped = false;  // by close
  bool was_ready = false;
  TunnelProblem problem = TunnelProblem::none;
  std::string detail;
};

// One ssh child at a time, via a Unix socket or a private stream to the host. It starts at
// once; after a drop of a ready connection it tries again after each of times.retry.
class Tunnel {
 public:
  explicit Tunnel(TunnelOptions options);
  Tunnel(const Tunnel&) = delete;
  Tunnel& operator=(const Tunnel&) = delete;
  ~Tunnel();

  [[nodiscard]] TunnelStatus status() const;
  [[nodiscard]] std::optional<TunnelEndpoint> endpoint() const;
  [[nodiscard]] const TunnelOptions& options() const { return options_; }
  // Starts again after a failure, or at once during a wait to try again; false while connecting
  // or connected.
  bool reconnect();
  // Signal all monitors before joining any one of them during server shutdown.
  void request_close();
  // Closes the input of ssh, waits for it up to times.stop, then SIGTERM, up to times.kill, then
  // SIGKILL; removes the socket.
  void close();

 private:
  void start();
  void join_monitor();
  void run(std::stop_token stop);
  // One connection, on another port while the port on the host is in use.
  TunnelEnd connect_once(std::stop_token stop);
  TunnelEnd connect_stream(std::stop_token stop);
  // One ssh child until it fails, is stopped, or connects and later ends; nullopt: the port on
  // the host is in use.
  std::optional<TunnelEnd> connect(TunnelAttempt& attempt, std::stop_token stop);
  // False when stopped.
  bool wait_to_retry(std::chrono::milliseconds wait, std::stop_token stop);
  void set(TunnelState state, TunnelProblem problem = TunnelProblem::none,
           std::string_view detail = {});

  TunnelOptions options_;
  std::mutex control_;  // reconnect and close, one at a time
  bool closed_ = false;
  mutable std::mutex mutex_;
  TunnelStatus status_;
  std::optional<TunnelEndpoint> endpoint_;
  bool waiting_ = false;  // to try again after a drop
  bool retry_now_ = false;
  std::condition_variable_any wake_;
  std::jthread monitor_;
};

}  // namespace maior::server
