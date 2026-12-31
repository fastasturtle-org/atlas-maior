#include "http/server.h"

#include <httplib.h>

#include <atomic>
#include <format>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace maior::http {
namespace {

constexpr std::size_t kMaxBody = 64 * 1024;
constexpr time_t kTimeoutSeconds = 10;

enum class Startup { waiting, ready, failed };

#if defined(_WIN32)
class WindowsListener final : public httplib::Server {
 public:
  struct Queue final : httplib::TaskQueue {
    WindowsListener& owner;
    std::unique_ptr<httplib::TaskQueue> pool;

    Queue(WindowsListener& server, std::unique_ptr<httplib::TaskQueue> workers) noexcept
        : owner(server), pool(std::move(workers)) {}

    bool enqueue(std::function<void()> job) override { return pool->enqueue(std::move(job)); }
    void on_idle() override { pool->on_idle(); }
    void shutdown() override {
      // The accept loop has exited. Refuse new connections before waiting on busy workers.
      owner.release_listener();
      pool->shutdown();
    }
  };

  WindowsListener() {
    set_idle_interval(0, 1000);  // Keep the 1 ms Windows poll even when idle.
    set_accept_handler([this](socket_t client) {
      // Accepted sockets can inherit the listener's mode. Workers use blocking I/O.
      u_long mode = 0;
      return !is_stopping() && ::ioctlsocket(client, FIONBIO, &mode) == 0;
    });
  }

  bool prepare() {
    // cpp-httplib calls accept even on a poll error, when the backlog may be empty.
    u_long mode = 1;
    return ::ioctlsocket(svr_sock_.load(), FIONBIO, &mode) == 0;
  }

  void stop_and_join(std::thread& listener) {
    {
      // The loop checks svr_sock_ even when every accept fails before a queue callback.
      // Closing its handle under WSAPoll can raise STATUS_INVALID_HANDLE.
      const std::lock_guard lock(mutex_);
      retiring_ = svr_sock_.exchange(INVALID_SOCKET);
    }
    if (listener.joinable()) listener.join();
    release_listener();  // A bind without a successful start has no queue.
    stop();
  }

 private:
  void release_listener() {
    const std::lock_guard lock(mutex_);
    if (retiring_ != INVALID_SOCKET) ::closesocket(std::exchange(retiring_, INVALID_SOCKET));
  }

  std::mutex mutex_;
  socket_t retiring_ = INVALID_SOCKET;
};
#endif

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
#if defined(_WIN32)
  WindowsListener server;
#else
  httplib::Server server;
#endif
  std::thread listener;
  std::atomic<Startup> startup = Startup::waiting;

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
    auto* pool = new WindowsListener::Queue(impl->server, create());
#else
    auto* pool = create().release();
#endif
    impl->publish(Startup::ready);
    return pool;
  };
  server.set_payload_max_length(kMaxBody);
  server.set_read_timeout(kTimeoutSeconds);
  server.set_write_timeout(kTimeoutSeconds);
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
#if defined(_WIN32)
  if (bound > 0 && !impl_->server.prepare()) {
    impl_->server.stop();
    return std::unexpected("could not configure the HTTP listener");
  }
#endif
  if (bound > 0) return static_cast<std::uint16_t>(bound);
  if (port == 0) return std::unexpected("cannot listen on 127.0.0.1");
  return std::unexpected(
      std::format("cannot listen on 127.0.0.1:{}: the port is in use or not allowed", port));
}

std::expected<void, std::string> Server::start() {
  if (impl_->listener.joinable()) return std::unexpected("the HTTP server is already running");
  impl_->startup.store(Startup::waiting);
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
  impl_->server.stop_and_join(impl_->listener);
#else
  impl_->server.stop();
  if (impl_->listener.joinable()) impl_->listener.join();
#endif
}

}  // namespace maior::http
