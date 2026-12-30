#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>

#include "api/message.h"

namespace maior::http {

using Handler = std::function<api::Response(const api::Request&)>;

// HTTP/1.1 on 127.0.0.1 only. Every request of every method goes to the one handler, on a
// worker thread of the server.
class Server {
 public:
  explicit Server(Handler handler);
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;
  ~Server();

  // Port 0: the system picks a free port. Returns the port.
  [[nodiscard]] std::expected<std::uint16_t, std::string> bind_loopback(std::uint16_t port = 0);
  // Blocks until stop().
  [[nodiscard]] std::expected<void, std::string> run();
  void stop();
  void wait_until_ready() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace maior::http
