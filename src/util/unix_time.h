#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>

namespace maior {

// Whole seconds since the Unix epoch in 32 bits, which last until 2106.
using UnixTime = std::uint32_t;

inline constexpr UnixTime kNoTime = std::numeric_limits<UnixTime>::max();

inline constexpr UnixTime kSecondsPerDay = 86'400;

// A file time later than this after the scan is not believed for the time of its directories.
inline constexpr UnixTime kFutureSlack = kSecondsPerDay;

[[nodiscard]] constexpr UnixTime to_unix_time(std::int64_t seconds) {
  return static_cast<UnixTime>(std::clamp<std::int64_t>(seconds, 0, kNoTime - 1));
}

[[nodiscard]] constexpr UnixTime add_seconds(UnixTime time, UnixTime seconds) {
  return to_unix_time(std::int64_t{time} + seconds);
}

[[nodiscard]] constexpr std::optional<UnixTime> known_time(UnixTime time) {
  if (time == kNoTime) return std::nullopt;
  return time;
}

}  // namespace maior
