#include "api/access.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <random>

namespace maior::api {
namespace {

bool is_api(std::string_view path) { return path.starts_with("/api/"); }

bool own_host(const AccessRules& rules, std::string_view host) {
  return host == std::format("127.0.0.1:{}", rules.port) ||
         host == std::format("localhost:{}", rules.port) ||
         (rules.public_origin && host == rules.public_origin->host);
}

bool own_origin(const AccessRules& rules, std::string_view origin) {
  return origin == std::format("http://127.0.0.1:{}", rules.port) ||
         origin == std::format("http://localhost:{}", rules.port) ||
         (rules.public_origin && origin == rules.public_origin->origin);
}

bool token_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '_';
}

}  // namespace

AccessCheck check_access(const AccessRules& rules, const Request& request) {
  if (!request.host || !own_host(rules, *request.host)) return AccessCheck::bad_host;
  if (request.origin && !own_origin(rules, *request.origin)) return AccessCheck::bad_origin;
  if (is_api(request.path) && (!request.token || !same_token(*request.token, rules.token))) {
    return AccessCheck::bad_token;
  }
  return AccessCheck::allowed;
}

std::string make_token() {
  std::random_device random;
  std::string token;
  for (int i = 0; i < 8; ++i) token += std::format("{:08x}", random());
  return token;
}

std::optional<std::string> token_problem(std::string_view token) {
  if (token.size() < kMinTokenSize) {
    return std::format("the token has fewer than {} characters", kMinTokenSize);
  }
  if (token.size() > kMaxTokenSize) {
    return std::format("the token has more than {} characters", kMaxTokenSize);
  }
  if (!std::ranges::all_of(token, token_char)) {
    return "the token may only have letters, digits, '-' and '_'";
  }
  return std::nullopt;
}

// Time depends only on the length, not on where the first difference is.
bool same_token(std::string_view a, std::string_view b) {
  if (a.size() != b.size() || a.empty()) return false;
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  }
  return diff == 0;
}

}  // namespace maior::api
