#include "util/unix_time.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>

namespace maior {
namespace {

TEST_CASE("a time is cut to the 32-bit range, which keeps one value for unknown") {
  CHECK(to_unix_time(0) == 0);
  CHECK(to_unix_time(1'700'000'000) == 1'700'000'000);
  CHECK(to_unix_time(-5) == 0);
  CHECK(to_unix_time(std::int64_t{1} << 40) == 4'294'967'294U);
  CHECK(to_unix_time(4'294'967'295) == 4'294'967'294U);
  CHECK(kNoTime == 4'294'967'295U);
}

TEST_CASE("only a known time has a value") {
  CHECK(known_time(12) == 12U);
  CHECK(known_time(0) == 0U);
  CHECK_FALSE(known_time(kNoTime));
}

}  // namespace
}  // namespace maior
