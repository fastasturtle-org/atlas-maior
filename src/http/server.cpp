#include "http/server.h"

#include <httplib.h>

#include <format>
#include <utility>

namespace maior::http {
namespace {

constexpr std::size_t kMaxBody = 64 * 1024;
constexpr time_t kTimeoutSeconds = 10;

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
};

Server::Server(Handler handler) : impl_(std::make_unique<Impl>()) {
  httplib::Server& server = impl_->server;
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

Server::~Server() = default;

std::expected<std::uint16_t, std::string> Server::bind_loopback(std::uint16_t port) {
  const int bound = port == 0 ? impl_->server.bind_to_any_port("127.0.0.1")
                              : (impl_->server.bind_to_port("127.0.0.1", port) ? port : -1);
  if (bound > 0) return static_cast<std::uint16_t>(bound);
  if (port == 0) return std::unexpected("cannot listen on 127.0.0.1");
  return std::unexpected(
      std::format("cannot listen on 127.0.0.1:{}: the port is in use or not allowed", port));
}

std::expected<void, std::string> Server::run() {
  if (!impl_->server.listen_after_bind()) return std::unexpected("the HTTP server failed");
  return {};
}

void Server::stop() { impl_->server.stop(); }

void Server::wait_until_ready() const { impl_->server.wait_until_ready(); }

}  // namespace maior::http
