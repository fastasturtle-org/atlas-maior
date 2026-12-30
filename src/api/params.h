#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "api/message.h"

namespace maior::api {

// A plain decimal number: no sign, exponent, "inf" or "nan".
[[nodiscard]] std::optional<double> parse_decimal(std::string_view text);

// Reads URL parameters with limits. Keeps only the first error; later reads return the
// fallback.
class Params {
 public:
  explicit Params(const Request& request) : request_(request) {}

  [[nodiscard]] bool ok() const { return error_.empty(); }
  [[nodiscard]] const std::string& error() const { return error_; }

  std::uint64_t count(std::string_view name, std::uint64_t min, std::uint64_t max,
                      std::optional<std::uint64_t> fallback = std::nullopt);
  // One to `most` whole numbers from min to max, separated by commas; repeated ones count once.
  std::vector<std::uint64_t> counts(std::string_view name, std::uint64_t min, std::uint64_t max,
                                    std::size_t most);
  double decimal(std::string_view name, double min, double max,
                 std::optional<double> fallback = std::nullopt);
  std::string_view text(std::string_view name, std::optional<std::string_view> fallback = {});

 private:
  void fail(std::string message);

  const Request& request_;
  std::string error_;
};

}  // namespace maior::api
