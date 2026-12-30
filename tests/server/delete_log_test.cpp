#include "server/delete_log.h"

#if !defined(_WIN32)
#include <sys/stat.h>  // mkfifo
#endif

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <filesystem>
#include <string>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using std::chrono::sys_days;

const auto kNoon = sys_days{std::chrono::year{2026} / 12 / 11} + std::chrono::hours{12};

std::string lines_of(const fs::path& file) { return test::read_text(file); }

TEST_CASE("a log line has the time in UTC, the place, its counts, the result and the set size") {
  const DeleteLogLine single{.path = "/r/a", .bytes = 4096, .files = 2, .result = "done"};
  const DeleteLogLine member{.path = "/r/b\"x",
                             .bytes = 0,
                             .files = 0,
                             .result = "skipped: changed since the scan",
                             .set_places = 3};
  CHECK(delete_log_text({{single, member}}, kNoon + std::chrono::milliseconds{1500}) ==
        "{\"time\":\"2026-12-11T12:00:01Z\",\"path\":\"/r/a\",\"bytes\":4096,\"files\":2,"
        "\"result\":\"done\"}\n"
        "{\"time\":\"2026-12-11T12:00:01Z\",\"path\":\"/r/b\\\"x\",\"bytes\":0,\"files\":0,"
        "\"result\":\"skipped: changed since the scan\",\"set_places\":3}\n");
}

TEST_CASE("the log is in the state folder of the home, private, and lines are appended") {
  const test::TempDir h;
  const fs::path home = fs::canonical(h.path());
  const test::TempHome scoped(home);
  const auto file = default_delete_log_file();
  REQUIRE(file);
  CHECK(*file == home / ".local/state/maior/deletes.log");

  const DeleteLogLine line{.path = "/r/a", .bytes = 1, .files = 1, .result = "done"};
  CHECK_FALSE(append_delete_log(*file, {{line}}, kNoon));
  CHECK_FALSE(append_delete_log(*file, {{line, line}}, kNoon));
  CHECK_FALSE(append_delete_log(*file, {}, kNoon));
  const std::string text = lines_of(*file);
  CHECK(std::ranges::count(text, '\n') == 3);
  CHECK(text.starts_with("{\"time\":\"2026-12-11T12:00:00Z\",\"path\":\"/r/a\""));
  if (test::kFileModes) {
    CHECK(test::file_mode(*file) == 0600);
    CHECK(test::file_mode(file->parent_path()) == 0700);
  }
}

TEST_CASE("a full log moves to .1 and a new one starts") {
  const test::TempDir t;
  const fs::path file = t.path() / "deletes.log";
  const DeleteLogLine line{.path = "/r/a", .bytes = 1, .files = 1, .result = "done"};
  REQUIRE_FALSE(append_delete_log(file, {{line}}, kNoon));
  test::write_text(t.path() / "deletes.log.1", "older");
  test::set_file_mode(file, 0600);
  {
    // Fill it to the limit with text of its own.
    const std::string filler(kDeleteLogLimit, 'x');
    test::write_text(file, filler);
    test::set_file_mode(file, 0600);
  }
  CHECK_FALSE(append_delete_log(file, {{line}}, kNoon));
  CHECK(fs::file_size(t.path() / "deletes.log.1") == kDeleteLogLimit);
  CHECK(lines_of(file) == delete_log_text({{line}}, kNoon));
}

TEST_CASE("a log that is a link, open to others, a pipe or a folder is not written", "[posix]") {
  const test::TempDir t;
  const DeleteLogLine line{.path = "/r/a", .bytes = 1, .files = 1, .result = "done"};

  const fs::path target = t.path() / "target";
  test::write_text(target, "mine");
  test::set_file_mode(target, 0600);
  const fs::path link = t.path() / "link.log";
  fs::create_symlink(target, link);
  const auto linked = append_delete_log(link, {{line}}, kNoon);
  REQUIRE(linked);
  CHECK_THAT(*linked, ContainsSubstring("link.log"));
  CHECK(lines_of(target) == "mine");

  const fs::path open = t.path() / "open.log";
  test::write_text(open, "");
  test::set_file_mode(open, 0644);
  CHECK(append_delete_log(open, {{line}}, kNoon));
  CHECK(lines_of(open).empty());

#if !defined(_WIN32)
  // No reader: the open must not wait.
  const fs::path pipe = t.path() / "pipe.log";
  REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
  CHECK(append_delete_log(pipe, {{line}}, kNoon));
#endif

  fs::create_directory(t.path() / "dir.log");
  CHECK(append_delete_log(t.path() / "dir.log", {{line}}, kNoon));
  test::write_text(t.path() / "file", "x");
  CHECK(append_delete_log(t.path() / "file/deletes.log", {{line}}, kNoon));
}

}  // namespace
}  // namespace maior::server
