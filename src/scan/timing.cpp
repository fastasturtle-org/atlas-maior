#include "scan/timing.h"

#include <cstdint>

namespace maior {
namespace {

double seconds_between(std::uint64_t start_ns, std::uint64_t end_ns) {
  return end_ns > start_ns ? static_cast<double>(end_ns - start_ns) / 1e9 : 0.0;
}

}  // namespace

Span Span::between(const os::Clocks& start, const os::Clocks& end) {
  return Span{
      .wall = seconds_between(start.total_ns, end.total_ns),
      .awake = seconds_between(start.awake_ns, end.awake_ns),
  };
}

}  // namespace maior
