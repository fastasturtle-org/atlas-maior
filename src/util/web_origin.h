#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace maior {

// The scheme, host and port of a web address, such as http://maior.localhost:1355.
struct WebOrigin {
  std::string origin;  // as in an Origin header: lower case, no default port
  std::string host;    // as in a Host header
};

// Only http:// or https://, a host name and an optional port, then "/" at most.
[[nodiscard]] std::optional<WebOrigin> parse_web_origin(std::string_view url);

}  // namespace maior
