#include "scan/timing.h"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <thread>

namespace maior {
namespace {

TEST_CASE("a clock difference above the limit means sleep") {
  const auto span = [](double wall, double awake) { return Span{.wall = wall, .awake = awake}; };
  CHECK_FALSE(span(10.0, 10.0).slept());
  CHECK_FALSE(span(10.0, 9.6).slept());
  CHECK_FALSE(span(10.0, 9.5).slept());
  CHECK(span(10.0, 9.4).slept());
  // An interrupted home scan: 36 minutes of wall time, 222 s awake.
  CHECK(span(2196.0, 222.0).slept());
}

TEST_CASE("a span is computed from two readings") {
  const Span span = Span::between({.awake_ns = 1'000'000'000, .total_ns = 5'000'000'000},
                                  {.awake_ns = 3'000'000'000, .total_ns = 9'000'000'000});
  CHECK(span.awake == 2.0);
  CHECK(span.wall == 4.0);
  CHECK(span.slept());
  // A clock that goes back gives 0, not an overflow.
  CHECK(Span::between({5, 5}, {4, 4}).wall == 0.0);
}

TEST_CASE("the timer measures the time while awake") {
  const Timer timer;
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  const Span span = timer.elapsed();
  CHECK(span.wall >= 0.025);
  CHECK(span.wall < 1.0);
  CHECK_FALSE(span.slept());
}

}  // namespace
}  // namespace maior
