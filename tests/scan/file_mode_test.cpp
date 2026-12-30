#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <new>
#include <stop_token>

#include "scan/os.h"
#include "scan/scan.h"
#include "support/counting_memory.h"
#include "support/files.h"
#include "support/find_dir.h"
#include "support/fixture.h"
#include "support/system.h"
#include "support/temp_dir.h"

namespace maior {
namespace {

ScanOptions file_mode(std::size_t threads) {
  return ScanOptions{.threads = threads, .file_mode = true};
}

using test::FailingMemory;

TEST_CASE("largest files of the fixture") {
  const test::Fixture fx;
  const auto res = scan(fx.root(), file_mode(4));
  REQUIRE(res);
  CHECK(res->file_count() == fx.files);

  std::vector<FileInfo> expected;
  for (const auto& path : fx.file_paths) {
    expected.push_back({.path = path, .allocated = test::allocated_bytes(path)});
  }
  std::ranges::stable_sort(expected, std::ranges::greater{}, &FileInfo::allocated);
  expected.resize(3);
  CHECK(expected[0].allocated > expected[1].allocated);
  CHECK(expected[1].allocated > expected[2].allocated);
  CHECK(expected[0].path == fx.root() / "a/aa/aa1.bin");

  CHECK(res->largest_files(3) == expected);
  CHECK(res->largest_files(0).empty());
  CHECK(res->largest_files(100).size() == fx.files);
}

TEST_CASE("totals are equal in the two modes") {
  const test::Fixture fx;
  const auto plain = scan(fx.root(), ScanOptions{});
  const auto files = scan(fx.root(), file_mode(3));
  REQUIRE(plain);
  REQUIRE(files);
  CHECK_FALSE(plain->files);
  CHECK(plain->largest_files(3).empty());
  REQUIRE(plain->dirs.size() == files->dirs.size());
  for (std::uint32_t id = 0; id < plain->dirs.size(); ++id) {
    const auto path = plain->dir_path(id);
    INFO(path);
    const auto other = test::find_dir(*files, path);
    REQUIRE(other);
    CHECK(plain->dirs[id].total == files->dirs[*other].total);
  }

  // The file records and the directories add up to the size of the root.
  std::uint64_t sum = 0;
  std::uint64_t logical = 0;
  for (const FileChunk& chunk : *files->files) {
    for (const FileRecord& record : chunk.records) {
      sum += record.allocated;
      logical += record.logical;
    }
  }
  CHECK(logical == files->root().total.logical);
  for (std::uint32_t id = 0; id < files->dirs.size(); ++id) {
    sum += test::allocated_bytes(files->dir_path(id));
  }
  CHECK(sum == files->root().total.allocated);
}

TEST_CASE("progress ends at the totals of the root") {
  const test::Fixture fixture;
  ScanProgress progress;
  const auto result = scan(fixture.root(), ScanOptions{.threads = 3, .progress = &progress});
  REQUIRE(result);
  const Totals& root = result->root().total;
  CHECK(progress.files.load() == root.files);
  CHECK(progress.dirs.load() == root.dirs);
  CHECK(progress.allocated.load() == root.allocated);
}

TEST_CASE("the big arrays of a scan come from the given resource") {
  const test::Fixture fixture;
  test::CountingMemory memory;
  {
    const auto result =
        scan(fixture.root(), ScanOptions{.threads = 3, .file_mode = true, .memory = &memory});
    REQUIRE(result);
    CHECK(result->file_count() == fixture.files);
    CHECK(memory.blocks() > 0);
    const auto plain = scan(fixture.root(), file_mode(3));
    REQUIRE(plain);
    CHECK(plain->root().total == result->root().total);
  }
  CHECK(memory.blocks() == 0);
}

TEST_CASE("a worker that runs out of memory fails the scan with bad_alloc") {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
  // The debug runtime of MSVC takes a small block from the allocator of a container also in a
  // move that may not throw: a failed allocation there ends the process.
  SKIP("MSVC debug containers allocate in noexcept moves");
#else
  const test::Fixture fixture;
  // A worker takes 3 blocks at least (the records and names of a file chunk, a node chunk); with
  // chunks of a fixed capacity a small scan may take only 5 in all.
  for (const int blocks : {0, 1, 2}) {
    INFO(blocks);
    FailingMemory memory(blocks);
    CHECK_THROWS_AS(
        scan(fixture.root(), ScanOptions{.threads = 3, .file_mode = true, .memory = &memory}),
        std::bad_alloc);
  }
#endif
}

TEST_CASE("a stopped scan fails as cancelled") {
  const test::Fixture fixture;
  std::stop_source stop;
  stop.request_stop();
  const auto result = scan(fixture.root(), ScanOptions{.threads = 2, .stop = stop.get_token()});
  REQUIRE_FALSE(result);
  CHECK(result.error() == std::errc::operation_canceled);
}

TEST_CASE("a scan with page memory gives the same totals") {
  const test::Fixture fixture;
  const auto paged =
      scan(fixture.root(), ScanOptions{.file_mode = true, .memory = os::page_memory()});
  const auto plain = scan(fixture.root(), file_mode(2));
  REQUIRE(paged);
  REQUIRE(plain);
  CHECK(paged->root().total == plain->root().total);
  CHECK(paged->file_count() == plain->file_count());
}

TEST_CASE("file and directory records keep their own times", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir dir;
  test::write_file(dir.path() / "d" / "old", 10);
  test::write_file(dir.path() / "d" / "new", 10);
  test::set_modified_time(dir.path() / "d" / "old", 1'000'000'000);
  test::set_modified_time(dir.path() / "d" / "new", 1'500'000'000);
  test::set_modified_time(dir.path() / "d", 1'200'000'000);
  test::set_modified_time(dir.path(), 1'100'000'000);
  const auto res = scan(dir.path(), file_mode(2));
  REQUIRE(res);
  REQUIRE(res->dirs.size() == 2);
  CHECK(res->root().modified == 1'100'000'000);
  CHECK(res->root().created == 1'100'000'000);
  CHECK(res->dirs[1].modified == 1'200'000'000);
  CHECK(res->dirs[1].created == 1'200'000'000);

  std::vector<std::pair<std::string, UnixTime>> files;
  for (const FileChunk& chunk : *res->files) {
    for (const FileRecord& record : chunk.records) {
      CHECK(record.created == record.modified);
      files.emplace_back(chunk.name(record), record.modified);
    }
  }
  std::ranges::sort(files);
  CHECK(files == std::vector<std::pair<std::string, UnixTime>>{{"new", 1'500'000'000},
                                                               {"old", 1'000'000'000}});
}

}  // namespace
}  // namespace maior
