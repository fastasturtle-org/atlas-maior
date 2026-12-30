#include "api/params.h"

#include <algorithm>
#include <format>

#include "util/parse_count.h"
#include "util/parse_double.h"

namespace maior::api {

std::optional<std::string_view> Request::param(std::string_view name) const {
  const auto found = std::ranges::find(params, name, [](const auto& p) { return p.first; });
  if (found == params.end()) return std::nullopt;
  return found->second;
}

std::optional<double> parse_decimal(std::string_view text) {
  const bool plain =
      std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
  if (text.empty() || !plain) return std::nullopt;
  return parse_double(text);
}

void Params::fail(std::string message) {
  if (error_.empty()) error_ = std::move(message);
}

std::uint64_t Params::count(std::string_view name, std::uint64_t min, std::uint64_t max,
                            std::optional<std::uint64_t> fallback) {
  const auto text = request_.param(name);
  if (!text) {
    if (!fallback) fail(std::format("missing parameter '{}'", name));
    return fallback.value_or(min);
  }
  const auto value = parse_count(*text);
  if (!value || *value < min || *value > max) {
    fail(std::format("'{}' must be a whole number from {} to {}", name, min, max));
    return fallback.value_or(min);
  }
  return *value;
}

std::vector<std::uint64_t> Params::counts(std::string_view name, std::uint64_t min,
                                          std::uint64_t max, std::size_t most) {
  const auto text = request_.param(name);
  if (!text) {
    fail(std::format("missing parameter '{}'", name));
    return {};
  }
  std::vector<std::uint64_t> values;
  std::string_view rest = *text;
  while (true) {
    const std::size_t comma = rest.find(',');
    const auto value = parse_count(rest.substr(0, comma));
    if (!value || *value < min || *value > max || values.size() == most) {
      fail(std::format("'{}' must be 1 to {} whole numbers from {} to {}, with commas between",
                       name, most, min, max));
      return {};
    }
    if (!std::ranges::contains(values, *value)) values.push_back(*value);
    if (comma == std::string_view::npos) break;
    rest = rest.substr(comma + 1);
  }
  return values;
}

double Params::decimal(std::string_view name, double min, double max,
                       std::optional<double> fallback) {
  const auto text = request_.param(name);
  if (!text) {
    if (!fallback) fail(std::format("missing parameter '{}'", name));
    return fallback.value_or(min);
  }
  const auto value = parse_decimal(*text);
  if (!value || *value < min || *value > max) {
    fail(std::format("'{}' must be a number from {} to {}", name, min, max));
    return fallback.value_or(min);
  }
  return *value;
}

std::string_view Params::text(std::string_view name, std::optional<std::string_view> fallback) {
  const auto text = request_.param(name);
  if (!text) {
    if (!fallback) fail(std::format("missing parameter '{}'", name));
    return fallback.value_or("");
  }
  return *text;
}

}  // namespace maior::api
