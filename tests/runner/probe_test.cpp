#include "runner/probe.h"

#include <catch2/catch_test_macros.hpp>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::runner {
namespace {

namespace fs = std::filesystem;

TEST_CASE("a readable directory gives access") {
  const test::TempDir dir;
  test::write_text(dir.path() / "secret.txt", "x");
  const Access access = check_access(dir.path());
  CHECK(access.runner_can_list);
  CHECK(access.child_du_can_read);
  CHECK(access.present());
  CHECK(access.protected_dir == dir.path());
}

TEST_CASE("an unreadable directory gives no access") {
  const test::TempDir dir;
  const auto locked = dir.path() / "locked";
  fs::create_directory(locked);
  fs::permissions(locked, fs::perms::none);
  const Access access = check_access(locked);
  fs::permissions(locked, fs::perms::owner_all);
  CHECK_FALSE(access.runner_can_list);
  CHECK_FALSE(access.child_du_can_read);
  CHECK_FALSE(access.present());
}

TEST_CASE("a missing directory gives no access") {
  const Access access = check_access("/no/such/dir/for/maior");
  CHECK_FALSE(access.present());
  CHECK_FALSE(access.child_du_can_read);
}

TEST_CASE("the protected directory is below the home") {
  CHECK(protected_dir("/Users/x") == "/Users/x/Library/Application Support/com.apple.TCC");
}

}  // namespace
}  // namespace maior::runner
