#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>

#include "api/message.h"

namespace httplib {
class TaskQueue;
}

namespace maior::http {

using Handler = std::function<api::Response(const api::Request&)>;
using QueueFactory = std::function<std::unique_ptr<httplib::TaskQueue>()>;

// HTTP/1.1 on 127.0.0.1 only. Every request of every method goes to the one handler, on a
// worker thread of the server.
class Server {
 public:
  explicit Server(Handler handler, QueueFactory queue = {});
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;
  ~Server();

  // Port 0: the system picks a free port. Returns the port.
  [[nodiscard]] std::expected<std::uint16_t, std::string> bind_loopback(std::uint16_t port = 0);
  // After bind_loopback(), start the listener and wait for its worker pool. A failed
  // start releases the port. stop() joins the listener, as does destruction.
  [[nodiscard]] std::expected<void, std::string> start();
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace maior::http
