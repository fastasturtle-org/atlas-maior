#pragma once

#include <cmath>
#include <optional>
#include <string_view>

#ifdef __APPLE__
#include <xlocale.h>

#include <cerrno>
#include <string>
#else
#include <charconv>
#endif

namespace maior {

// Callers check the number syntax (JSON or unsigned decimal) before conversion.
[[nodiscard]] inline std::optional<double> parse_double(std::string_view text) {
  if (text.empty()) return std::nullopt;
#ifdef __APPLE__
  // Floating-point from_chars requires macOS 26. Keep the decimal point independent
  // of the user's locale without changing the process or thread locale.
  static const locale_t numeric = newlocale(LC_NUMERIC_MASK, "C", nullptr);
  if (!numeric) return std::nullopt;
  const std::string input(text);
  char* end = nullptr;
  errno = 0;
  const double value = strtod_l(input.c_str(), &end, numeric);
  if (end != input.c_str() + input.size() || (errno == ERANGE && value == 0)) return std::nullopt;
#else
  double value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
#endif
  if (!std::isfinite(value)) return std::nullopt;
  return value;
}

}  // namespace maior
