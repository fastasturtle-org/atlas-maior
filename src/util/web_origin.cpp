#include "util/web_origin.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <format>

namespace maior {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool host_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

std::optional<std::uint16_t> port_number(std::string_view text) {
  std::uint16_t port = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), port);
  if (text.empty() || error != std::errc{} || end != text.data() + text.size() || port == 0) {
    return std::nullopt;
  }
  return port;
}

}  // namespace

std::optional<WebOrigin> parse_web_origin(std::string_view url) {
  std::string text(url);
  std::ranges::transform(text, text.begin(), lower);
  std::string_view rest = text;
  std::string_view scheme;
  std::uint16_t default_port = 0;
  if (rest.starts_with("http://")) {
    scheme = "http";
    default_port = 80;
  } else if (rest.starts_with("https://")) {
    scheme = "https";
    default_port = 443;
  } else {
    return std::nullopt;
  }
  rest.remove_prefix(scheme.size() + 3);
  if (rest.ends_with('/')) rest.remove_suffix(1);

  const std::size_t colon = rest.find(':');
  const std::string_view name = rest.substr(0, colon);
  if (name.empty() || !std::ranges::all_of(name, host_char)) return std::nullopt;
  std::string host(name);
  if (colon != std::string_view::npos) {
    const auto port = port_number(rest.substr(colon + 1));
    if (!port) return std::nullopt;
    if (*port != default_port) host += std::format(":{}", *port);
  }
  return WebOrigin{.origin = std::format("{}://{}", scheme, host), .host = host};
}

}  // namespace maior
