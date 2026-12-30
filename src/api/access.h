#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "api/message.h"
#include "util/web_origin.h"

namespace maior::api {

struct AccessRules {
  std::string token;
  std::uint16_t port = 0;
  // A local proxy in front of the server: its Host and Origin are accepted too.
  std::optional<WebOrigin> public_origin;
};

enum class AccessCheck { allowed, bad_host, bad_origin, bad_token };

// Host and Origin for every request (against DNS rebinding and other sites); the token only for
// /api/, because the static files hold no data.
[[nodiscard]] AccessCheck check_access(const AccessRules& rules, const Request& request);

// 64 hex digits from std::random_device.
[[nodiscard]] std::string make_token();

inline constexpr std::size_t kMinTokenSize = 32;
inline constexpr std::size_t kMaxTokenSize = 256;

// Why a token from outside (a token file) cannot be used, or nullopt if it can.
[[nodiscard]] std::optional<std::string> token_problem(std::string_view token);

[[nodiscard]] bool same_token(std::string_view a, std::string_view b);

}  // namespace maior::api
