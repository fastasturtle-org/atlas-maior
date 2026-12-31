#include "http/server.h"

#include <httplib.h>

#include <atomic>
#include <format>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace maior::http {
namespace {

constexpr std::size_t kMaxBody = 64 * 1024;
constexpr time_t kTimeoutSeconds = 10;

enum class Startup { waiting, ready, failed };

std::optional<std::string> header(const httplib::Request& request, const char* name) {
  if (!request.has_header(name)) return std::nullopt;
  return request.get_header_value(name);
}

api::Request to_api(const httplib::Request& request) {
  api::Request out{
      .method = request.method,
      .path = request.path,
      .host = header(request, "Host"),
      .origin = header(request, "Origin"),
      .token = header(request, "X-Maior-Token"),
  };
  for (const auto& [name, value] : request.params) out.params.emplace_back(name, value);
  return out;
}

void from_api(const api::Response& response, httplib::Response& out) {
  out.status = response.status;
  for (const auto& [name, value] : response.headers) out.set_header(name, value);
  if (!response.body.empty() || !response.content_type.empty()) {
    out.set_content(response.body, response.content_type);
  }
}

}  // namespace

struct Server::Impl {
  httplib::Server server;
  std::thread listener;
  std::atomic<Startup> startup = Startup::waiting;

#if defined(_WIN32)
  // Closing a socket under WSAPoll can raise STATUS_INVALID_HANDLE. The listener checks
  // for stop on both paths through its accept loop, so it closes its own socket even
  // when requests arrive continuously or all workers are busy.
  std::atomic<bool> stopping = false;
  struct WindowsQueue final : httplib::TaskQueue {
    Impl& owner;
    std::unique_ptr<httplib::TaskQueue> pool;

    WindowsQueue(Impl& server, std::unique_ptr<httplib::TaskQueue> workers) noexcept
        : owner(server), pool(std::move(workers)) {}

    bool stop_requested() const {
      if (!owner.stopping.load()) return false;
      owner.server.stop();
      return true;
    }

    bool enqueue(std::function<void()> job) override {
      return !stop_requested() && pool->enqueue(std::move(job));
    }
    void on_idle() override {
      if (!stop_requested()) pool->on_idle();
    }
    void shutdown() override { pool->shutdown(); }
  };
#endif

  void publish(Startup status) {
    startup.store(status);
    startup.notify_one();
  }

  void listen() noexcept {
    try {
      (void)server.listen_after_bind();
    } catch (...) {
      // cpp-httplib joins any workers it started, then rethrows on this thread.
    }
    // Both an invalid socket and an exception before the queue exists must wake start().
    if (startup.load() == Startup::waiting) publish(Startup::failed);
  }
};

Server::Server(Handler handler, QueueFactory queue) : impl_(std::make_unique<Impl>()) {
  httplib::Server& server = impl_->server;
  // cpp-httplib's is_running() becomes true before it starts any workers.
  server.new_task_queue = [impl = impl_.get(), make = std::move(queue),
                           defaults = std::move(server.new_task_queue)] {
    const auto create = [&] {
      auto pool = make ? make() : std::unique_ptr<httplib::TaskQueue>(defaults());
      if (!pool) throw std::runtime_error("missing HTTP worker pool");
      return pool;
    };
#if defined(_WIN32)
    // Allocate the wrapper before starting any workers.
    auto* pool = new Impl::WindowsQueue(*impl, create());
#else
    auto* pool = create().release();
#endif
    impl->publish(Startup::ready);
    return pool;
  };
  server.set_payload_max_length(kMaxBody);
  server.set_read_timeout(kTimeoutSeconds);
  server.set_write_timeout(kTimeoutSeconds);
#if defined(_WIN32)
  server.set_idle_interval(0, 1000);  // Keep the 1 ms Windows poll even when idle.
#endif
  // Not the default SO_REUSEPORT: with it a second server binds a port that is already in use.
  // SO_REUSEADDR still lets a restart take the port back while old connections are in TIME_WAIT.
  // On Windows SO_REUSEADDR lets another socket take a port in use; SO_EXCLUSIVEADDRUSE keeps
  // the port ours, and there a port in TIME_WAIT can be bound again anyway.
  server.set_socket_options([](socket_t socket) {
#if defined(_WIN32)
    httplib::set_socket_opt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
    httplib::set_socket_opt(socket, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
  });
  server.set_pre_routing_handler(
      [handler = std::move(handler)](const httplib::Request& request, httplib::Response& out) {
        from_api(handler(to_api(request)), out);
        return httplib::Server::HandlerResponse::Handled;
      });
}

Server::~Server() { stop(); }

std::expected<std::uint16_t, std::string> Server::bind_loopback(std::uint16_t port) {
  const int bound = port == 0 ? impl_->server.bind_to_any_port("127.0.0.1")
                              : (impl_->server.bind_to_port("127.0.0.1", port) ? port : -1);
  if (bound > 0) return static_cast<std::uint16_t>(bound);
  if (port == 0) return std::unexpected("cannot listen on 127.0.0.1");
  return std::unexpected(
      std::format("cannot listen on 127.0.0.1:{}: the port is in use or not allowed", port));
}

std::expected<void, std::string> Server::start() {
  if (impl_->listener.joinable()) return std::unexpected("the HTTP server is already running");
  impl_->startup.store(Startup::waiting);
#if defined(_WIN32)
  impl_->stopping.store(false);
#endif
  try {
    impl_->listener = std::thread([impl = impl_.get()] { impl->listen(); });
  } catch (const std::system_error&) {
    stop();
    return std::unexpected("could not start the HTTP listener");
  }
  impl_->startup.wait(Startup::waiting);
  if (impl_->startup.load() == Startup::ready) return {};
  stop();
  return std::unexpected("could not start the HTTP server");
}

void Server::stop() {
#if defined(_WIN32)
  impl_->stopping.store(true);
  if (impl_->listener.joinable()) impl_->listener.join();
  impl_->server.stop();  // A bind without a successful start still owns its socket.
#else
  impl_->server.stop();
  if (impl_->listener.joinable()) impl_->listener.join();
#endif
}

}  // namespace maior::http
