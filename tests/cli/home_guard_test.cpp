#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <format>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior {
namespace {

std::string version_command() { return std::format("{} --version", test::quoted(MAIOR_BINARY)); }

TEST_CASE("the maior binary never runs with the real home of the account") {
  const auto real = test::account_home();
  REQUIRE_FALSE(real.empty());
  {
    const test::TempHome home(real);
    CHECK_THROWS(test::run_command(version_command()));
    CHECK_THROWS(test::run_command(version_command(), {.home = real}));
  }
  {
    const test::TempHome home("relative/home");
    CHECK_THROWS(test::run_command(version_command()));
  }
  {
    const test::TempHome home("/");
    CHECK_THROWS(test::run_command(version_command()));
  }
  const test::TempDir temp;
  CHECK(test::run_command(version_command(), {.home = temp.path()}).exit_code == 0);
  {
    const test::TempHome home(temp.path());
    CHECK(test::run_command(version_command()).exit_code == 0);
  }
  // Other commands do not need a test home.
  const test::TempHome home(real);
  // starts_with: cmd.exe keeps the space before the redirection of run_command.
  CHECK(test::run_command("echo hello").out.starts_with("hello"));
}

TEST_CASE("a command that does not end is killed at its time limit", "[posix]") {
  const auto start = std::chrono::steady_clock::now();
  const auto result =
      test::run_command("sleep 30 & sleep 30", {.timeout = std::chrono::seconds(1)});
  CHECK(result.timed_out);
  CHECK(result.exit_code == -1);
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
}

}  // namespace
}  // namespace maior
