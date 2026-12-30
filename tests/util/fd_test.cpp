#include "util/fd.h"

#include <catch2/catch_test_macros.hpp>

namespace maior {
namespace {

TEST_CASE("a call interrupted by a signal is repeated") {
  int calls = 0;
  const auto result = retry_eintr([&] {
    ++calls;
    if (calls <= 3) {
      errno = EINTR;
      return -1;
    }
    return calls;
  });
  REQUIRE(result);
  CHECK(*result == 4);
  CHECK(calls == 4);
}

TEST_CASE("other errors are not repeated") {
  int calls = 0;
  const auto result = retry_eintr([&] {
    ++calls;
    errno = EACCES;
    return -1;
  });
  REQUIRE_FALSE(result);
  CHECK(result.error() == std::errc::permission_denied);
  CHECK(calls == 1);
}

#if !defined(_WIN32)
TEST_CASE("a failed close reports EBADF", "[posix]") {
  const auto result = retry_eintr([] { return ::close(-1); });
  REQUIRE_FALSE(result);
  CHECK(result.error() == std::errc::bad_file_descriptor);
}
#endif

}  // namespace
}  // namespace maior
