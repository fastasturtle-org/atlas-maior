#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <thread>

#include "scan/scan.h"
#include "support/files.h"
#include "support/find_dir.h"
#include "support/fixture.h"
#include "support/temp_dir.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

// Restores the permissions so the temp dir can be removed.
class Locked {
 public:
  explicit Locked(fs::path path) : path_(std::move(path)) {
    fs::permissions(path_, fs::perms::none);
  }
  Locked(const Locked&) = delete;
  Locked& operator=(const Locked&) = delete;
  ~Locked() {
    std::error_code ignored;
    fs::permissions(path_,
                    fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                        fs::perms::others_read | fs::perms::others_exec,
                    ignored);
  }

 private:
  fs::path path_;
};

// [posix]: a folder locked by its mode.
TEST_CASE("an unreadable directory is reported", "[posix]") {
  const test::Fixture fx;
  const auto locked_path = fx.root() / "b/bb";
  const std::uint64_t hidden_logical = 70'000;  // b/bb/bbb/deep.bin
  const Locked locked(locked_path);

  const auto res = scan(fx.root(), ScanOptions{});
  REQUIRE(res);
  REQUIRE(res->errors.size() == 1);
  CHECK(res->errors[0].path == locked_path);
  CHECK(res->errors[0].kind == ErrorKind::read_dir);
  CHECK(res->errors[0].error == std::errc::permission_denied);

  // b/bb itself counts; b/bb/bbb and deep.bin are invisible.
  const Totals root = res->root().total;
  CHECK(root.dirs == fx.dirs - 1);
  CHECK(root.files == fx.files - 1);
  CHECK(root.logical == fx.logical - hidden_logical);
  const auto a = test::find_dir(*res, fx.root() / "a");
  REQUIRE(a);
  CHECK(res->dirs[*a].total.logical == 10'000 + 200'000 + 4'096);
}

TEST_CASE("a hard link record survives an unreadable second folder", "[posix]") {
  const test::TempDir temp;
  const auto hidden = temp.path() / "hidden";
  test::write_file(hidden / "data", 5000);
  fs::create_hard_link(hidden / "data", temp.path() / "visible");
  const Locked locked(hidden);
  const auto result = scan(temp.path(), ScanOptions{.file_mode = true});
  REQUIRE(result);
  REQUIRE(result->errors.size() == 1);
  CHECK(result->errors.front().path == hidden);
  CHECK(result->root().total.logical == 5000);
  REQUIRE(result->files);
  REQUIRE(result->files->size() == 1);
  const auto& chunk = result->files->front();
  REQUIRE(chunk.hard_links.size() == 1);
  CHECK(chunk.hard_links.front().record == 0);
  CHECK(chunk.hard_links.front().logical == 5000);
}

TEST_CASE("entries removed during the scan") {
  const test::TempDir t;
  for (int d = 0; d < 50; ++d) {
    const auto dir = t.path() / std::format("d{}", d);
    for (int f = 0; f < 100; ++f) {
      test::write_file(dir / std::format("f{}", f), 1);
      test::write_file(dir / "sub" / std::format("g{}", f), 1);
    }
  }
  std::atomic<bool> removed = false;
  std::jthread remover([&] {
    for (int d = 0; d < 50; ++d) {
      std::error_code ignored;
      fs::remove_all(t.path() / std::format("d{}", d), ignored);
    }
    removed = true;
  });
  int scans = 0;
  while (!removed || scans == 0) {
    const auto res = scan(t.path(), ScanOptions{});
    REQUIRE(res);
    CHECK(res->root().total.files <= 50 * 200);
    ++scans;
  }
  remover.join();
  const auto res = scan(t.path(), ScanOptions{});
  REQUIRE(res);
  CHECK(res->root().total.files == 0);
}

TEST_CASE("a missing root fails the scan") {
  const test::TempDir t;
  const auto res = scan(t.path() / "missing", ScanOptions{});
  REQUIRE_FALSE(res);
  CHECK(res.error() == std::errc::no_such_file_or_directory);
}

}  // namespace
}  // namespace maior
