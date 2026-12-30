#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "util/unix_time.h"

namespace maior::query {

inline constexpr int kAgeClassCount = 6;
inline constexpr int kUnknownAge = -1;

// Upper bounds of the classes below the oldest: 1 week, 1 month, 6 months, 1 year, 3 years.
inline constexpr std::array<UnixTime, kAgeClassCount - 1> kAgeSteps{
    7 * kSecondsPerDay, 30 * kSecondsPerDay, 182 * kSecondsPerDay, 365 * kSecondsPerDay,
    1095 * kSecondsPerDay};

// The classes against one reference time: 0 for the youngest, kAgeClassCount - 1 for the oldest.
// A time after the reference is in the youngest class.
class AgeScale {
 public:
  explicit constexpr AgeScale(UnixTime reference) {
    for (std::size_t i = 0; i < kAgeSteps.size(); ++i) {
      latest_[i] = std::int64_t{reference} - std::int64_t{kAgeSteps[i]};
    }
  }

  [[nodiscard]] constexpr int of(std::optional<UnixTime> modified) const {
    return modified ? older_than(*modified) : kUnknownAge;
  }

  // Index of a class in per-class arrays: the classes in order, then unknown.
  [[nodiscard]] constexpr std::size_t slot(std::optional<UnixTime> modified) const {
    return modified ? static_cast<std::size_t>(older_than(*modified)) : kAgeClassCount;
  }

 private:
  // The number of steps the time is at least as old as; no branch, for long walks.
  [[nodiscard]] constexpr int older_than(UnixTime modified) const {
    int steps = 0;
    for (const std::int64_t latest : latest_)
      steps += static_cast<int>(std::int64_t{modified} <= latest);
    return steps;
  }

  // The latest time of each class above the youngest.
  std::array<std::int64_t, kAgeSteps.size()> latest_{};
};

[[nodiscard]] constexpr int age_class(std::optional<UnixTime> modified, UnixTime reference) {
  return AgeScale(reference).of(modified);
}

}  // namespace maior::query
