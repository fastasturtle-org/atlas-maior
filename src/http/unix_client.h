#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace maior::http {

// One request to an HTTP server behind a Unix socket (the forward of an ssh child). No body.
struct SocketRequest {
  std::string method;  // GET or POST
  std::string target;  // path and query, already encoded
  std::string host;    // the Host header
  std::string token;   // the X-Maior-Token header
  std::chrono::milliseconds timeout{30'000};
  std::size_t max_body = 64 * 1024 * 1024;
};

struct SocketAnswer {
  int status = 0;
  std::string content_type;
  std::string body;
  std::optional<std::string> retry_after;
};

// down: no connection, or it closed before an answer.
enum class SocketError { down, timeout, too_large, bad_answer };

// Windows SSH hosts use private pipes. Socket requests there return down.
[[nodiscard]] std::expected<SocketAnswer, SocketError> socket_request(
    const std::filesystem::path& socket, const SocketRequest& request);

}  // namespace maior::http
