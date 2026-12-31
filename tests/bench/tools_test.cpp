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

TEST_CASE("a benchmark needs a build to count the tree") {
  const auto result = run(Config{});
  REQUIRE_FALSE(result);
  CHECK(result.error() == "missing maior build");
}

TEST_CASE("benchmarks label compared builds and count with the first after the rounds", "[posix]") {
  const test::TempDir dir;
  const auto first = dir.path() / "first";
  const auto second = dir.path() / "second";
  const auto log = dir.path() / "calls";
  const auto summary = dir.path() / "summary";
  test::write_text(summary, R"({"root":{"files":7,"dirs":3},"error_count":1})");
  for (const auto& program : {first, second}) {
    test::write_script(program, R"sh(
name=${0##*/}
printf '%s %s\n' "$name" "$*" >> "${0%/*}/calls"
if [ "$1" = --version ]; then echo "$name v1"; fi
if [ "$3" = --json ]; then cat "$2/summary"; fi
)sh");
  }
  Config config{.path = dir.path(),
                .mode = {.runs = 2},
                .only_tool = "maior-files",
                .builds = {identify_build(first), identify_build(second)},
                .threads = 3};
  const auto result = run(config);
  REQUIRE(result);
  const auto& report = result->report;
  REQUIRE(report.rows.size() == 2);
  CHECK(report.rows[0].name == "maior-files@A");
  CHECK(report.rows[1].name == "maior-files@B");
  CHECK(report.rows[1].version == "second v1 (file mode)");
  CHECK(report.files == 7);
  CHECK(report.dirs == 3);
  CHECK(report.maior_errors == 1);
  const std::string scan = "scan " + dir.path().string();
  const auto a = "first " + scan + " --threads 3 --files 10\n";
  const auto b = "second " + scan + " --threads 3 --files 10\n";
  const auto counts = "first " + scan + " --json --threads 3\n";
  // Warm-up, round one, round two in reverse, then the untimed scan.
  CHECK(test::read_text(log) ==
        "first --version\nsecond --version\n" + a + b + a + b + b + a + counts);

  test::write_text(log, "");
  test::write_text(summary, R"({"root":{"files":"unknown","dirs":3}})");
  config.builds.resize(1);
  config.mode.cold = true;
  config.only_tool = "maior";
  const auto single = run(config);
  REQUIRE(single);
  REQUIRE(single->report.rows.size() == 1);
  CHECK(single->report.rows.front().name == "maior");
  CHECK(single->report.files == 0);
  CHECK(single->report.dirs == 3);
  CHECK(single->report.maior_errors == 0);
  CHECK(test::read_text(log) == "first " + scan + " --threads 3\n" + counts);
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
