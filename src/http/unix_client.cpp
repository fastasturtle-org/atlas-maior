#include "http/unix_client.h"

#include <httplib.h>

namespace maior::http {

std::expected<SocketAnswer, SocketError> socket_request(const std::filesystem::path& socket,
                                                        const SocketRequest& request) {
  httplib::Client client(socket.string());
  client.set_address_family(AF_UNIX);
  client.set_connection_timeout(request.timeout);
  client.set_read_timeout(request.timeout);
  client.set_write_timeout(request.timeout);
  client.set_max_timeout(request.timeout);
  client.set_payload_max_length(request.max_body);
  // The target is built and encoded by the caller; it goes on the wire as it is.
  client.set_path_encode(false);
  client.set_keep_alive(false);
  const httplib::Headers headers{{"Host", request.host}, {"X-Maior-Token", request.token}};
  httplib::Result result = request.method == "POST" ? client.Post(request.target, headers)
                                                    : client.Get(request.target, headers);
  if (!result) {
    switch (result.error()) {
      case httplib::Error::Timeout:
      case httplib::Error::ConnectionTimeout:
        return std::unexpected(SocketError::timeout);
      case httplib::Error::ExceedMaxPayloadSize:
        return std::unexpected(SocketError::too_large);
      case httplib::Error::Connection:
      case httplib::Error::ConnectionClosed:
      case httplib::Error::Read:
      case httplib::Error::Write:
        return std::unexpected(SocketError::down);
      default:
        return std::unexpected(SocketError::bad_answer);
    }
  }
  SocketAnswer answer{.status = result->status,
                      .content_type = result->get_header_value("Content-Type"),
                      .body = std::move(result->body)};
  if (result->has_header("Retry-After")) {
    answer.retry_after = result->get_header_value("Retry-After");
  }
  return answer;
}

}  // namespace maior::http
