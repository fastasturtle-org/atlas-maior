#include "query/age.h"

#include <catch2/catch_test_macros.hpp>

namespace maior::query {
namespace {

constexpr UnixTime kScanEnd = 1'800'000'000;
constexpr UnixTime kDay = kSecondsPerDay;

int age_of(UnixTime seconds_old) { return age_class(kScanEnd - seconds_old, kScanEnd); }

TEST_CASE("an age on a step goes to the older class") {
  CHECK(age_of(7 * kDay) == 1);
  CHECK(age_of(30 * kDay) == 2);
  CHECK(age_of(182 * kDay) == 3);
  CHECK(age_of(365 * kDay) == 4);
  CHECK(age_of(1095 * kDay) == 5);
}

TEST_CASE("one second before a step stays in the younger class") {
  CHECK(age_of(0) == 0);
  CHECK(age_of(7 * kDay - 1) == 0);
  CHECK(age_of(30 * kDay - 1) == 1);
  CHECK(age_of(182 * kDay - 1) == 2);
  CHECK(age_of(365 * kDay - 1) == 3);
  CHECK(age_of(1095 * kDay - 1) == 4);
  CHECK(age_of(kScanEnd) == 5);
}

TEST_CASE("a time after the scan is in the youngest class, and no time is unknown") {
  CHECK(age_class(kScanEnd + 1, kScanEnd) == 0);
  CHECK(age_class(kScanEnd + 3650 * kDay, kScanEnd) == 0);
  CHECK(age_class(std::nullopt, kScanEnd) == kUnknownAge);
}

TEST_CASE("unknown has the slot after the oldest class") {
  const AgeScale scale(kScanEnd);
  CHECK(scale.slot(kScanEnd) == 0);
  CHECK(scale.slot(0) == kAgeClassCount - 1);
  CHECK(scale.slot(std::nullopt) == kAgeClassCount);
}

}  // namespace
}  // namespace maior::query
