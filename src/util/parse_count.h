#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace maior {

// The whole text as a count: decimal digits only, no sign or space; nullopt on overflow.
[[nodiscard]] inline std::optional<std::uint64_t> parse_count(std::string_view text) {
  std::uint64_t number = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
  if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
  return number;
}

}  // namespace maior
