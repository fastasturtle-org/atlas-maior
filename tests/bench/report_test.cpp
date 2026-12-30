#include "bench/report.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <ranges>
#include <string>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::bench {
namespace {

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

Sample sample(double wall, std::uint64_t mib) {
  return Sample{.wall = wall,
                .max_rss = mib * 1024 * 1024,
                .code = 0,
                .user = wall / 2.0,
                .system = wall * 3.0,
                .slept = false};
}

Report report(Mode mode) {
  return Report{
      .date = "2026-12-07 22:00:00 CET",
      .path = "/tmp/x",
      .mode = mode,
      .files = 10,
      .dirs = 3,
      .maior_errors = 0,
      .commit = "abc1234",
      .maior_threads = "default (12)",
      .machine = "Mac15,9, Apple M3 Max, 64 GiB",
      .macos = "26.6.2 (25G83)",
      .rows = {{"maior",
                "maior 0.1.0",
                "maior scan /tmp/x",
                {sample(0.3, 10), sample(0.1, 12), sample(0.2, 11)}},
               {"du", "BSD du", "du -skx /tmp/x", {sample(1.0, 2)}}},
      .skipped = {{"pdu", "not found in PATH"}},
      .runner_access = std::nullopt,
  };
}

TEST_CASE("statistics of the samples") {
  const auto st = stats({sample(0.3, 10), sample(0.1, 12), sample(0.2, 11)});
  REQUIRE(st);
  CHECK(st->median == 0.2);
  CHECK(st->min == 0.1);
  CHECK(st->max == 0.3);
  CHECK(st->peak == 12 * 1024 * 1024);
  CHECK(stats({sample(1.0, 1), sample(2.0, 1)})->median == 1.5);
  CHECK_FALSE(stats({}));
}

TEST_CASE("samples where the system slept are left out") {
  Sample long_run = sample(500.0, 99);
  long_run.slept = true;
  const auto st = stats({sample(0.3, 10), long_run, sample(0.1, 12)});
  REQUIRE(st);
  CHECK(st->median == 0.2);
  CHECK(st->max == 0.3);
  CHECK(st->peak == 12 * 1024 * 1024);
  CHECK_FALSE(stats({long_run}));

  Report r = report(Mode{.cold = false, .runs = 3});
  r.rows[0].samples[2].slept = true;
  CHECK_THAT(r.render(),
             ContainsSubstring("| maior | 2 (1 invalid: system slept) | 0.200 | 0.100 | 0.300 |"));
  for (Sample& s : r.rows[0].samples) s.slept = true;
  CHECK_THAT(
      r.render(),
      ContainsSubstring("| maior | 0 (3 invalid: system slept) | - | - | - | - | - | - | 0 |"));
}

Sample with_system(double wall, double system) {
  Sample s = sample(wall, 1);
  s.system = system;
  return s;
}

TEST_CASE("a run with system CPU far above the usual of its tool is disturbed") {
  // 1.5 times the median and 0.1 s above it, both needed.
  CHECK(disturbed({with_system(1, 1.0), with_system(1, 1.0), with_system(3, 1.51)}) ==
        std::vector<bool>{false, false, true});
  CHECK(disturbed({with_system(1, 1.0), with_system(1, 1.0), with_system(3, 1.5)}) ==
        std::vector<bool>{false, false, false});
  CHECK(disturbed({with_system(1, 0.01), with_system(1, 0.01), with_system(1, 0.09)}) ==
        std::vector<bool>{false, false, false});
  // Fewer than 3 runs where the Mac did not sleep: no rule.
  CHECK(disturbed({with_system(1, 1.0), with_system(3, 9.0)}) == std::vector<bool>{false, false});
  Sample slept = with_system(1, 1.0);
  slept.slept = true;
  CHECK(disturbed({with_system(1, 1.0), slept, with_system(3, 9.0)}) ==
        std::vector<bool>{false, false, false});
  // A slept run is never disturbed and does not count for the median.
  slept.system = 50.0;
  CHECK(disturbed({with_system(1, 1.0), slept, with_system(1, 1.0), with_system(3, 9.0)}) ==
        std::vector<bool>{false, false, false, true});

  const auto st = stats({with_system(1.0, 1.0), with_system(3.0, 2.0), with_system(1.2, 1.1)});
  REQUIRE(st);
  CHECK(st->median == 1.1);
  CHECK(st->max == 1.2);
  CHECK(st->system_median == 1.05);
}

TEST_CASE("the report lists disturbed runs apart and names them in the header") {
  Report r = report(Mode{.cold = false, .runs = 3});
  CHECK_THAT(r.render(), ContainsSubstring("| Disturbed runs | none |"));
  r.rows[0].samples = {with_system(1.0, 1.0), with_system(2.5, 2.0), with_system(1.2, 1.1)};
  const std::string text = r.render();
  CHECK_THAT(text, ContainsSubstring("| Disturbed runs | 1 (maior 1): system CPU far above the "
                                     "usual; not used for the stats |"));
  CHECK_THAT(text,
             ContainsSubstring("| maior | 2 (1 disturbed: 2.500 s) | 1.100 | 1.000 | 1.200 |"));
  r.rows[0].samples[0].slept = true;
  r.rows[0].samples.push_back(with_system(1.1, 1.0));
  CHECK_THAT(r.render(), ContainsSubstring("| maior | 2 (1 invalid: system slept; 1 disturbed: "
                                           "2.500 s) |"));
  Report cold = report(Mode{.cold = true, .runs = 1});
  CHECK_FALSE(cold.render().contains("Disturbed"));
}

TEST_CASE("each field of the report has a value") {
  const std::string text = report(Mode{.cold = false, .runs = 3}).render();
  for (const std::string_view label :
       {"Date", "Path", "Mode", "Files counted by maior", "Directories counted by maior",
        "maior errors", "maior commit", "maior threads", "Tool versions", "Machine", "macOS"}) {
    INFO(label);
    const std::string start = std::format("| {} | ", label);
    const auto at = text.find(start);
    REQUIRE(at != std::string::npos);
    const auto end = text.find(" |\n", at + start.size());
    CHECK(end > at + start.size());
  }
  CHECK_THAT(text, ContainsSubstring("| Mode | warm"));
  CHECK_THAT(text, ContainsSubstring("maior: maior 0.1.0; du: BSD du"));
  CHECK_THAT(text,
             ContainsSubstring("| maior | 3 | 0.200 | 0.100 | 0.300 | 12.0 | 0.10 | 0.60 | 0 |"));
  CHECK_THAT(text, ContainsSubstring("| pdu | skipped: not found in PATH |"));
  CHECK_THAT(text, ContainsSubstring("- du: `du -skx /tmp/x`"));
}

TEST_CASE("exit codes are listed once each") {
  Report r = report(Mode{.cold = false, .runs = 3});
  r.rows[0].samples[0].code = 1;
  r.rows[0].samples[1].code = std::nullopt;
  CHECK_THAT(r.render(), ContainsSubstring("| 0, 1, signal |"));
}

TEST_CASE("a value with a bar does not break the table") {
  Report r = report(Mode{.cold = false, .runs = 3});
  r.machine = "a|b\nc";
  CHECK_THAT(r.render(), ContainsSubstring("| Machine | a\\|b c |"));
}

TEST_CASE("a cold report is marked") {
  Report r = report(Mode{.cold = true, .runs = 1});
  r.rows.resize(1);
  r.rows[0].samples.resize(1);
  const std::string text = r.render();
  CHECK_THAT(text, StartsWith("# Atlas Maior benchmark (cold)"));
  CHECK_THAT(text, ContainsSubstring("| Mode | cold"));
}

TEST_CASE("the access of the runner is a field only for a runner benchmark") {
  Report r = report(Mode{.cold = false, .runs = 3});
  CHECK_FALSE(r.render().contains("Full Disk Access"));
  r.runner_access = true;
  CHECK_THAT(r.render(), ContainsSubstring("| Full Disk Access of the runner | present |"));
  r.runner_access = false;
  CHECK_THAT(r.render(), ContainsSubstring("| Full Disk Access of the runner | not present |"));
}

TEST_CASE("a report never replaces a file") {
  const test::TempDir dir;
  const auto first = write_new(dir.path() / "results", "2026-12-07-220000", "one");
  const auto second = write_new(dir.path() / "results", "2026-12-07-220000", "two");
  REQUIRE(first);
  REQUIRE(second);
  CHECK(first->filename() == "2026-12-07-220000.md");
  CHECK(second->filename() == "2026-12-07-220000-2.md");
  CHECK(test::read_text(*first) == "one");
  CHECK(test::read_text(*second) == "two");
}

}  // namespace
}  // namespace maior::bench
