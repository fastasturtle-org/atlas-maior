#include <catch2/catch_test_macros.hpp>
#include <format>
#include <string>
#include <string_view>

#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json_value.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

// A scan writes nothing in the home folder; the home is a temp folder all the same.
const fs::path& scan_home() {
  static const test::TempDir home;
  return home.path();
}

// The path with '/' on every system, as the tree has it.
test::CommandResult maior_scan(const fs::path& path, std::string_view options = "") {
  return test::run_command(std::format("{} scan {} {}", test::quoted(MAIOR_BINARY),
                                       test::quoted(path.generic_string()), options),
                           {.home = scan_home()});
}

// big/ (300 000 + 1 000 bytes), small/ (5 000 bytes), mid/ (40 000 bytes), top.txt.
void make_tree(const fs::path& root) {
  test::write_file(root / "big/huge.bin", 300'000);
  test::write_file(root / "big/inner/little.bin", 1'000);
  test::write_file(root / "small/s.bin", 5'000);
  test::write_file(root / "mid/m.bin", 40'000);
  test::write_file(root / "top.txt", 10);
}

// The text of a JSON object that holds no nested object, from its key to its closing brace.
std::string object_text(const std::string& json, std::string_view key, std::size_t from = 0) {
  const std::size_t start = json.find(std::format("\"{}\": {{", key), from);
  REQUIRE(start != std::string::npos);
  return json.substr(start, json.find('}', start) - start + 1);
}

#if defined(_WIN32)
TEST_CASE("a bare drive scans the current folder with a hint about the root", "[windows]") {
  const test::TempDir t;
  const auto drive = t.path().root_name().string();
  REQUIRE(drive.size() == 2);
  test::write_text(t.path() / "only-here.txt", "test");
  const auto result =
      test::run_command(std::format("cd /d {} && {} scan --json {}", test::quoted(t.path()),
                                    test::quoted(MAIOR_BINARY), drive),
                        {.home = scan_home()});
  REQUIRE(result.exit_code == 0);
  CHECK(result.err.contains("current folder"));
  CHECK(result.err.contains(drive + "/"));
  CHECK(result.out.contains("\"files\": 1"));
}
#endif

TEST_CASE("text output") {
  const test::TempDir t;
  make_tree(t.path());
  const auto run = maior_scan(t.path());
  REQUIRE(run.exit_code == 0);
  const std::string& text = run.out;
  INFO(text);
  CHECK(text.starts_with(t.path().generic_string() + "\n"));
  CHECK(text.contains("logical size   337.9 KiB  (346010 bytes)"));
  CHECK(text.contains("files                  5\n"));
  CHECK(text.contains("directories            4\n"));
  const auto big = text.find("  big/");
  const auto mid = text.find("  mid/");
  const auto small = text.find("  small/");
  CHECK(big < mid);
  CHECK(mid < small);
  CHECK_FALSE(text.contains("inner/"));
  CHECK(text.contains("(files in this directory)"));
  CHECK(text.contains("Errors: 0\n"));
  CHECK(text.contains("Elapsed: "));
  CHECK_FALSE(text.contains("Largest files"));
}

TEST_CASE("JSON output") {
  const test::TempDir t;
  make_tree(t.path());
  const auto run = maior_scan(t.path(), "--json");
  REQUIRE(run.exit_code == 0);
  const std::string& json = run.out;
  INFO(json);
  CHECK(json.starts_with(
      std::format("{{\n  \"path\": \"{}\",\n  \"elapsed_ms\": ", t.path().generic_string())));
  const std::string root = object_text(json, "root");
  CHECK(root.contains("\"logical\": 346010,"));
  CHECK(root.contains("\"files\": 5,"));
  CHECK(root.contains("\"dirs\": 4\n"));
  const std::string usage = object_text(json, "usage");
  CHECK(usage.contains("\"user_ms\": "));
  CHECK(usage.contains("\"peak_memory_bytes\": "));
  CHECK_FALSE(usage.contains("\"peak_memory_bytes\": 0\n"));

  const auto big = json.find("\"name\": \"big\",\n      \"allocated\": ");
  const auto mid = json.find("\"name\": \"mid\"");
  const auto small = json.find("\"name\": \"small\"");
  REQUIRE(big != std::string::npos);
  CHECK(big < mid);
  CHECK(mid < small);
  const std::string big_object = json.substr(big, json.find('}', big) - big);
  CHECK(big_object.contains("\"logical\": 301000,"));
  CHECK(big_object.contains("\"files\": 2,"));
  CHECK(big_object.contains("\"dirs\": 1\n"));
  CHECK(json.ends_with("  \"error_count\": 0,\n  \"errors\": []\n}\n"));
  CHECK_FALSE(json.contains("largest_files"));
  CHECK_FALSE(json.contains("system_slept"));
}

TEST_CASE("scan diagnostics keep file mode but omit paths, largest files and warnings") {
  const test::TempDir t;
  make_tree(t.path());
  for (const auto* flags : {"--diagnostics --reader walk --threads 2 --files 1",
                            "--json --diagnostics --files 1 --threads 2 --cross private-missing"}) {
    const auto run = maior_scan(t.path(), flags);
    REQUIRE(run.exit_code == 0);
    CHECK_FALSE(run.err.contains("private-missing"));
    CHECK_FALSE(run.out.contains("huge.bin"));
    CHECK_FALSE(run.out.contains(t.path().filename().string()));
    const auto parsed = parse_json(run.out);
    REQUIRE(parsed);
    JsonFields fields(&*parsed);
    CHECK(fields.text("requested_reader") == "walk");
    CHECK(fields.text("reader") == "walk");
    REQUIRE(fields.get("fallback"));
    CHECK(fields.get("fallback")->is_null());
    CHECK_FALSE(fields.boolean("no_mft_timeout"));
    CHECK(fields.count("threads") == 2);
    CHECK(fields.number("active_ms") == fields.number("elapsed_ms"));
    CHECK(fields.number("approval_ms") == 0);
    CHECK(fields.count("error_count") == 0);
    CHECK_FALSE(fields.optional("path"));
    CHECK_FALSE(fields.optional("children"));
    CHECK_FALSE(fields.optional("largest_files"));
    CHECK_FALSE(fields.optional("errors"));
    JsonFields totals(fields.get("root"));
    CHECK(totals.count("logical") == 346010);
    CHECK(totals.count("files") == 5);
    CHECK(totals.count("dirs") == 4);
    CHECK(totals.ok());
    CHECK(fields.ok());
  }
}

TEST_CASE("diagnostic failures do not print the path or an invalid argument") {
  const test::TempDir t;
  const auto failed = maior_scan(t.path() / "private-missing", "--diagnostics");
  CHECK(failed.exit_code == 1);
  CHECK(failed.out == "{\"error\":\"scan_failed\"}\n");
  CHECK(failed.err.empty());
  for (const auto* flags : {"--threads private-argument --diagnostics", "--cross --diagnostics"}) {
    const auto invalid = maior_scan(t.path(), flags);
    CHECK(invalid.exit_code == 2);
    CHECK(invalid.out == "{\"error\":\"usage\"}\n");
    CHECK(invalid.err.empty());
  }
}

TEST_CASE("file mode lists the largest files") {
  const test::TempDir t;
  make_tree(t.path());
  const auto run = maior_scan(t.path(), "--files 2 --threads 2");
  REQUIRE(run.exit_code == 0);
  INFO(run.out);
  const auto section = run.out.find("Largest files:\n");
  REQUIRE(section != std::string::npos);
  const std::string lines = run.out.substr(section, run.out.find("\n\n", section) - section);
  const auto first = lines.find('\n');
  const auto second = lines.find('\n', first + 1);
  REQUIRE(second != std::string::npos);
  CHECK(lines.find('\n', second + 1) == std::string::npos);
  CHECK(lines.substr(0, second).ends_with("  " + (t.path() / "big/huge.bin").generic_string()));
  CHECK(lines.ends_with("  " + (t.path() / "mid/m.bin").generic_string()));

  const auto json_run = maior_scan(t.path(), "--files 3 --json");
  REQUIRE(json_run.exit_code == 0);
  const std::string& json = json_run.out;
  INFO(json);
  const auto files = json.find("\"largest_files\": [");
  REQUIRE(files != std::string::npos);
  const auto huge = json.find((t.path() / "big/huge.bin").generic_string(), files);
  const auto mid = json.find((t.path() / "mid/m.bin").generic_string(), files);
  const auto small = json.find((t.path() / "small/s.bin").generic_string(), files);
  CHECK(huge < mid);
  CHECK(mid < small);
  CHECK(small < json.find("\"error_count\""));
}

TEST_CASE("scan uses one spelling of the root in the summary and the file list") {
  const test::TempDir t;
  const std::string root = (t.path() / "data").generic_string();
  test::write_file(t.path() / "data/file", 123);
  const std::string input = fs::path::preferred_separator == '/'
                                ? t.path().generic_string() + "//data"
                                : (t.path() / "data").string();
  for (const std::string_view flag : {"--json", ""}) {
    const auto run =
        test::run_command(std::format("{} scan {} --files 1 {}", test::quoted(MAIOR_BINARY),
                                      test::quoted(input), flag),
                          {.home = scan_home()});
    INFO(run.out);
    REQUIRE(run.exit_code == 0);
    CHECK_FALSE(run.out.contains(input));
    CHECK(run.out.contains(root + "/file"));
    if (flag.empty()) {
      CHECK(run.out.starts_with(root + "\n"));
    } else {
      CHECK(run.out.contains(std::format("\"path\": \"{}\"", root)));
    }
  }
}

TEST_CASE("folding repeated slashes keeps a symlink before dot-dot", "[posix]") {
  const test::TempDir t;
  fs::create_directories(t.path() / "target/sub");
  fs::create_directory_symlink("target/sub", t.path() / "link");
  test::write_file(t.path() / "target/data/real", 123);
  test::write_file(t.path() / "data/wrong", 456);
  const std::string input = t.path().generic_string() + "//link/../data";
  const auto run = test::run_command(
      std::format("{} scan {} --files 1 --json", test::quoted(MAIOR_BINARY), test::quoted(input)),
      {.home = scan_home()});
  INFO(run.out);
  REQUIRE(run.exit_code == 0);
  CHECK(run.out.contains("/link/../data/real"));
}

TEST_CASE("a missing path fails") {
  const test::TempDir t;
  const auto run = maior_scan(t.path() / "no-such-dir");
  CHECK(run.exit_code == 1);
  CHECK(run.out.empty());
  CHECK(run.err.contains("cannot scan"));
  // The text of the system: strerror, or the message of Windows.
  CHECK((run.err.contains("No such file or directory") ||
         run.err.contains("cannot find the file specified")));
}

TEST_CASE("a bad option is a usage error") {
  const test::TempDir t;
  const auto run = maior_scan(t.path(), "--fast");
  CHECK(run.exit_code == 2);
  CHECK(run.out.empty());
  CHECK(run.err.contains("unknown option '--fast'"));
  CHECK(run.err.contains("Usage: maior scan"));
}

// A binary tree of directories, 10 levels, one file in each inner directory. A depth-first walk
// keeps one sibling waiting on each level, so each thread holds up to 10 parents open.
void make_binary_tree(const fs::path& dir, int depth) {
  if (depth == 0) return;
  test::write_file(dir / "f", 100);
  for (const char* side : {"l", "r"}) {
    fs::create_directories(dir / side);
    make_binary_tree(dir / side, depth - 1);
  }
}

test::CommandResult scan_with_limit(const fs::path& path, std::string_view limit) {
  // ulimit -S lowers only the soft limit; maior raises it again.
  return test::run_command(std::format("ulimit -S -n {} && exec {} scan {} --json --threads 4",
                                       limit, test::quoted(MAIOR_BINARY), test::quoted(path)),
                           {.home = scan_home()});
}

// [posix]: ulimit.
TEST_CASE("a low limit of open files", "[posix]") {
  const test::TempDir t;
  make_binary_tree(t.path(), 10);
  const auto normal = scan_with_limit(t.path(), "$(ulimit -H -n)");
  REQUIRE(normal.exit_code == 0);
  const std::string root = object_text(normal.out, "root");
  CHECK(root.contains("\"files\": 1023,"));
  CHECK(root.contains("\"dirs\": 2046\n"));

  const auto low = scan_with_limit(t.path(), "12");
  INFO(low.out);
  REQUIRE(low.exit_code == 0);
  CHECK(low.out.contains("\"error_count\": 0,"));
  CHECK(object_text(low.out, "root") == root);
}

}  // namespace
}  // namespace maior
