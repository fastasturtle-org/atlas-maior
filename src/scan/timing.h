#pragma once

#include "scan/os.h"

namespace maior {

// Both clocks tick together while awake. If wall time gets ahead of awake time by more than
// this, the Mac slept during the measurement and the number is junk.
inline constexpr double kSleepLimitSeconds = 0.5;

struct Span {
  double wall = 0;   // seconds, sleep included
  double awake = 0;  // seconds

  [[nodiscard]] static Span between(const os::Clocks& start, const os::Clocks& end);
  [[nodiscard]] bool slept() const { return wall - awake > kSleepLimitSeconds; }
};

class Timer {
 public:
  Timer() : start_(os::read_clocks()) {}

  [[nodiscard]] Span elapsed() const { return Span::between(start_, os::read_clocks()); }

 private:
  os::Clocks start_;
};

}  // namespace maior
