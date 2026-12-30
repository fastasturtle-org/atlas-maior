#include "runner/bench_report.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::runner {
namespace {

using Catch::Matchers::ContainsSubstring;

Response bench_response(const std::filesystem::path& report) {
  return Response{
      .ok = true,
      .op = "bench",
      .runner_version = "0.1.0",
      .runner_commit = "abc",
      .bench = BenchResult{.report_stem = "2026-12-07-1200", .report_file = report},
  };
}

TEST_CASE("the report of the runner is copied and never replaces a file") {
  const test::TempDir state;
  const test::TempDir out;
  const std::string text = "# Report\n| Full Disk Access of the runner | present |\n";
  test::write_text(state.path() / "output.txt", text);
  const Response response = bench_response(state.path() / "output.txt");
  const auto first = save_runner_report(response, out.path());
  REQUIRE(first);
  CHECK(first->text == text);
  CHECK(first->file == out.path() / "2026-12-07-1200.md");
  CHECK(test::read_text(first->file) == text);
  const auto second = save_runner_report(response, out.path());
  REQUIRE(second);
  CHECK(second->file == out.path() / "2026-12-07-1200-2.md");
}

TEST_CASE("a failed or wrong runner benchmark is not saved") {
  const test::TempDir state;
  const test::TempDir out;
  Response failed = bench_response(state.path() / "output.txt");
  failed.ok = false;
  failed.error = "no tools";
  CHECK_THAT(save_runner_report(failed, out.path()).error(), ContainsSubstring("no tools"));

  test::write_text(state.path() / "output.txt", "# Report without the access\n");
  CHECK_THAT(save_runner_report(bench_response(state.path() / "output.txt"), out.path()).error(),
             ContainsSubstring("does not state the access"));
  CHECK(std::filesystem::is_empty(out.path()));
}

}  // namespace
}  // namespace maior::runner
