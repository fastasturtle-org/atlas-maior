#include "runner/lock.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <vector>

#include "runner/paths.h"
#include "scan/os.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::runner {
namespace {

using Catch::Matchers::ContainsSubstring;

int dead_pid() {
  const auto child = os::spawn(std::vector<std::string>{"/usr/bin/true"}, os::Output::discard,
                               os::Output::discard);
  REQUIRE(child);
  REQUIRE(os::wait_child(child->pid));
  REQUIRE_FALSE(os::process_alive(child->pid));
  return child->pid;
}

TEST_CASE("a held lock gives a busy error") {
  const test::TempDir dir;
  const int me = os::process_id();
  {
    auto first = Lock::acquire(dir.path(), me);
    REQUIRE(first);
    CHECK(lock_holder(dir.path()) == me);
    const auto second = Lock::acquire(dir.path(), me);
    REQUIRE_FALSE(second);
    CHECK_THAT(second.error(), ContainsSubstring(std::format(
                                   "the runner is busy with another request (process {})", me)));
  }
  CHECK_FALSE(std::filesystem::exists(dir.path() / kLockFile));
  CHECK(Lock::acquire(dir.path(), me));
}

TEST_CASE("the lock of a dead process is taken") {
  const test::TempDir dir;
  test::write_text(dir.path() / kLockFile, std::to_string(dead_pid()));
  const auto lock = Lock::acquire(dir.path(), os::process_id());
  REQUIRE(lock);
  CHECK(lock_holder(dir.path()) == os::process_id());
}

TEST_CASE("a broken lock file is taken") {
  const test::TempDir dir;
  test::write_text(dir.path() / kLockFile, "not a pid");
  const auto lock = Lock::acquire(dir.path(), 42);
  REQUIRE(lock);
  CHECK(lock_holder(dir.path()) == 42);
}

TEST_CASE("a missing state directory is an error, not busy") {
  const test::TempDir dir;
  const auto lock = Lock::acquire(dir.path() / "none", 42);
  REQUIRE_FALSE(lock);
  CHECK_THAT(lock.error(), ContainsSubstring("cannot take the runner lock"));
}

}  // namespace
}  // namespace maior::runner
