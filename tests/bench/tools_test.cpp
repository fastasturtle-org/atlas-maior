#include "bench/tools.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <string>

#include "bench/bench.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::bench {
namespace {

using Catch::Matchers::ContainsSubstring;

TEST_CASE("a missing tool is skipped with the reason") {
  const std::vector<Spec> specs{{"nosuch", {"maior-no-such-tool-4f1c9", "/no/such/dir/tool"}, {}}};
  const auto found = detect(specs, kFixedSearchPath, "26.0");
  REQUIRE(found.size() == 1);
  const auto* skipped = std::get_if<Skipped>(&found[0]);
  REQUIRE(skipped);
  CHECK(skipped->name == "nosuch");
  CHECK(skipped->reason == "`maior-no-such-tool-4f1c9` not found, `/no/such/dir/tool` not found");
}

// [posix]: the tools are shell scripts found in a PATH of the POSIX form.
TEST_CASE("a present tool is found in the search path", "[posix]") {
  const test::TempDir dir;
  const auto program = dir.path() / "fake-tool";
  test::write_script(program, "echo 'fake-tool 1.2.3'");
  test::write_text(dir.path() / "other" / "fake-tool", "not executable");
  const std::string search_path = (dir.path() / "other").string() + "::" + dir.path().string();
  const auto found = detect({{"fake", {"fake-tool"}, {"-x"}}}, search_path, "26.0");
  const auto* tool = std::get_if<Tool>(&found.at(0));
  REQUIRE(tool);
  CHECK(tool->program == program);
  CHECK(tool->version == "fake-tool 1.2.3");
  CHECK(tool->command_line("/p") == program.string() + " -x /p");
}

// [posix]: the tools are shell scripts found in a PATH of the POSIX form.
TEST_CASE("GNU du is not taken as gdu", "[posix]") {
  const std::string gnu =
      "du (GNU coreutils) 9.6\nCopyright (C) 2025 Free Software Foundation, Inc.\n";
  CHECK(is_gnu_coreutils(gnu));
  CHECK_FALSE(is_gnu_coreutils("Version:\t v5.39.0\nBuilt time:\t ...\n"));
  CHECK(version_line("gdu", "Version:\t v5.39.0\nBuilt user: brew\n", "26") == "gdu v5.39.0");
  CHECK(version_line("du", "du: unrecognized option `--version'", "26.6") ==
        "BSD du of macOS 26.6");
  CHECK(version_line("dua", "\n  dua 3.1.1\n", "26") == "dua 3.1.1");

  const test::TempDir dir;
  test::write_script(dir.path() / "gdu", "printf 'du (GNU coreutils) 9.6\\n'");
  const auto found = detect({{"gdu", {"gdu-go", "gdu"}, {}}}, dir.path().string(), "26");
  const auto* skipped = std::get_if<Skipped>(&found.at(0));
  REQUIRE(skipped);
  CHECK_THAT(skipped->reason, ContainsSubstring("`gdu` is GNU coreutils du, not gdu"));
}

TEST_CASE("the reference tools stay on one volume and only total the tree") {
  const auto specs = reference_specs();
  REQUIRE(specs.size() == 4);
  CHECK(specs[0].programs == std::vector<std::string>{"/usr/bin/du"});
  CHECK(specs[0].args == std::vector<std::string>{"-s", "-k", "-x"});
  CHECK(specs[1].programs == std::vector<std::string>{"gdu-go", "gdu"});
}

// [posix]: the tools are shell scripts found in a PATH of the POSIX form.
TEST_CASE("one run gives the exit code and the times", "[posix]") {
  const test::TempDir dir;
  const auto program = dir.path() / "tool";
  test::write_script(program, "test -d \"$1\" && echo noise && exit 3");
  const Tool tool{"tool", program, {}, {}, "1"};
  const auto result = run_once(tool, dir.path());
  REQUIRE(result);
  CHECK(result->code == 3);
  CHECK(result->wall > 0);
  CHECK(result->max_rss > 0);
  CHECK_FALSE(result->slept);

  const Tool missing{"missing", dir.path() / "none", {}, {}, "1"};
  const auto failed = run_once(missing, dir.path());
  REQUIRE_FALSE(failed);
  CHECK_THAT(failed.error(), ContainsSubstring("cannot start"));
}

}  // namespace
}  // namespace maior::bench
