#include "http/unix_client.h"

namespace maior::http {

// Windows SSH hosts use private pipes, without a socket forward.
std::expected<SocketAnswer, SocketError> socket_request(const std::filesystem::path&,
                                                        const SocketRequest&) {
  return std::unexpected(SocketError::down);
}

}  // namespace maior::http
