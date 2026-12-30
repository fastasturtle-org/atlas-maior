#include "util/saturate.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <limits>

namespace maior {
namespace {

constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();

TEST_CASE("sizes stop at the largest value instead of wrapping") {
  CHECK(saturating_add(2, 3) == 5);
  CHECK(saturating_add(kMax - 1, 1) == kMax);
  CHECK(saturating_add(kMax - 1, 2) == kMax);
  CHECK(saturating_add(kMax, kMax) == kMax);
  CHECK(blocks_to_bytes(0) == 0);
  CHECK(blocks_to_bytes(8) == 4096);
  CHECK(blocks_to_bytes(kMax / 512) == kMax / 512 * 512);
  CHECK(blocks_to_bytes(kMax / 512 + 1) == kMax);
  CHECK(blocks_to_bytes(std::uint64_t{1} << 56) == kMax);
}

}  // namespace
}  // namespace maior
