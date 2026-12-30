#include "scan/walk.h"

#if defined(__APPLE__)
#include <fcntl.h>
#endif

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <fstream>
#include <vector>

#include "scan/os.h"
#include "scan/scan.h"
#include "support/files.h"
#include "support/find_dir.h"
#include "support/fixture.h"
#include "support/temp_dir.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

ScanOptions with_threads(std::size_t threads) { return ScanOptions{.threads = threads}; }

TEST_CASE("a subdirectory is entered only on the volume of the root") {
  const auto dir = [](std::int32_t dev, bool mount_point) {
    return os::Entry{.name = "d", .kind = os::Kind::dir, .dev = dev, .mount_point = mount_point};
  };
  CHECK(same_volume(dir(7, false), 7));
  CHECK_FALSE(same_volume(dir(8, false), 7));
  // The bulk read gives a mount point the device of the parent volume.
  CHECK_FALSE(same_volume(dir(7, true), 7));
}

TEST_CASE("the link set groups the links of each file") {
  LinkSet links;
  links.add(1, 10, Link{.name = "a"});
  links.add(1, 10, Link{.name = "b"});
  links.add(2, 10, Link{.name = "c"});
  auto groups = links.take();
  std::ranges::sort(groups, {}, &std::vector<Link>::size);
  REQUIRE(groups.size() == 2);
  CHECK(groups[0].size() == 1);
  CHECK(groups[1].size() == 2);
  CHECK(links.take().empty());
}

TEST_CASE("fixture counts and logical size") {
  const test::Fixture fx;
  const auto res = scan(fx.root(), with_threads(4));
  REQUIRE(res);
  const Totals root = res->root().total;
  CHECK(root.files == fx.files);
  CHECK(root.dirs == fx.dirs);
  CHECK(root.logical == fx.logical);
  CHECK(res->dirs.size() == fx.dirs + 1);
  CHECK(res->errors.empty());

  // a = a1.bin, empty-a, aa/{aa1.bin, aa2.bin}, aa/aaa
  const auto a = test::find_dir(*res, fx.root() / "a");
  REQUIRE(a);
  const Totals total = res->dirs[*a].total;
  CHECK(total.files == 4);
  CHECK(total.dirs == 2);
  CHECK(total.logical == 10'000 + 200'000 + 4'096);
  const Totals own = res->dirs[*a].own;
  CHECK(own.files == 2);
  CHECK(own.dirs == 1);
  CHECK(own.logical == 10'000);
}

// [posix]: compares with du.
TEST_CASE("size on disk matches du", "[posix]") {
  const test::Fixture fx;
  const auto res = scan(fx.root(), with_threads(4));
  REQUIRE(res);
  const auto du = test::du_k(fx.root());
  CHECK(du.size() == res->dirs.size());
  for (const auto& [kib, path] : du) {
    INFO(path);
    const auto id = test::find_dir(*res, path);
    REQUIRE(id);
    // du -k rounds the 512-byte blocks up to KiB.
    CHECK((res->dirs[*id].total.allocated + 1023) / 1024 == kib);
  }
}

TEST_CASE("one thread gives the same result") {
  const test::Fixture fx;
  const auto one = scan(fx.root(), with_threads(1));
  const auto four = scan(fx.root(), with_threads(4));
  REQUIRE(one);
  REQUIRE(four);
  CHECK(one->root().total == four->root().total);
}

#if defined(__APPLE__)
TEST_CASE("full APFS clones split the data once in both modes and diverge after a write") {
  const test::TempDir t;
  const auto a = t.path() / "a";
  test::write_file(a, 1024 * 1024);
  const auto bytes = test::allocated_bytes(a);
  if (!os::clone_at(AT_FDCWD, a.string(), AT_FDCWD, (t.path() / "b").string()))
    SKIP("no clone support on test volume");
  REQUIRE(os::clone_at(AT_FDCWD, a.string(), AT_FDCWD, (t.path() / "c").string()));
  for (const auto threads : {1u, 4u}) {
    for (const bool files : {false, true}) {
      const auto res = scan(t.path(), ScanOptions{.threads = threads, .file_mode = files});
      REQUIRE(res);
      CHECK(res->shared_clones);
      CHECK(res->root().total.allocated == bytes + test::allocated_bytes(t.path()));
      CHECK(res->root().total.logical == 3 * 1024 * 1024);
      if (files) {
        const auto largest = res->largest_files(3);
        REQUIRE(largest.size() == 3);
        CHECK(largest.front().allocated == (bytes + 2) / 3);
        CHECK(largest.back().allocated == bytes / 3);
      }
    }
  }
  std::fstream(t.path() / "c", std::ios::in | std::ios::out | std::ios::binary).put('x');
  const auto changed = scan(t.path(), ScanOptions{});
  REQUIRE(changed);
  CHECK(changed->root().total.allocated ==
        bytes + test::allocated_bytes(t.path() / "c") + test::allocated_bytes(t.path()));
}
#endif

// [posix]: compares with du.
TEST_CASE("a hard-linked file is counted one time", "[posix]") {
  const test::TempDir t;
  fs::create_directories(t.path() / "x");
  fs::create_directories(t.path() / "y");
  const auto file = t.path() / "x/one-mib.bin";
  test::write_file(file, 1024 * 1024);
  fs::create_hard_link(file, t.path() / "y/link.bin");
  const std::uint64_t one = test::allocated_bytes(file);
  REQUIRE(one >= 1024 * 1024);

  const auto res = scan(t.path(), with_threads(4));
  REQUIRE(res);
  const Totals root = res->root().total;
  // Directories have no blocks on APFS; added anyway to stay exact elsewhere.
  const std::uint64_t dirs = test::allocated_bytes(t.path()) +
                             test::allocated_bytes(t.path() / "x") +
                             test::allocated_bytes(t.path() / "y");
  CHECK(root.allocated == one + dirs);
  CHECK(root.logical == 1024 * 1024);
  CHECK(root.files == 2);
  // du counts a hard link once too.
  CHECK((root.allocated + 1023) / 1024 == test::du_k(t.path()).back().first);
}

TEST_CASE("a hard-linked file counts at its first path in every scan") {
  const test::TempDir t;
  // Many folders, so the threads reach the links in a different order each time.
  for (int i = 0; i < 40; ++i) {
    for (int j = 0; j < 20; ++j) {
      test::write_file(t.path() / std::format("d{:02}/f{:02}", i, j), 10);
    }
  }
  test::write_file(t.path() / "d39/linked.bin", 256 * 1024);
  for (int i = 0; i < 39; i += 3) {
    fs::create_hard_link(t.path() / "d39/linked.bin", t.path() / std::format("d{:02}/link", i));
  }
  const std::uint64_t one = test::allocated_bytes(t.path() / "d39/linked.bin");
  const std::uint64_t small = test::allocated_bytes(t.path() / "d00/f00");
#if defined(_WIN32)
  // NTFS child listings report zero even if a directory handle has index space.
  constexpr std::uint64_t folder = 0;
#else
  const std::uint64_t folder = test::allocated_bytes(t.path() / "d00");
#endif
  for (int run = 0; run < 20; ++run) {
    INFO("run " << run);
    const auto res = scan(t.path(), ScanOptions{.threads = 8, .file_mode = run % 2 == 1});
    REQUIRE(res);
    const auto first = test::find_dir(*res, t.path() / "d00");
    const auto last = test::find_dir(*res, t.path() / "d39");
    REQUIRE(first);
    REQUIRE(last);
    CHECK(res->dirs[*first].own.allocated == folder + one + 20 * small);
    CHECK(res->dirs[*last].own.logical == 20 * 10);
    CHECK(res->root().total.logical == 256 * 1024 + 800 * 10);
    if (!res->files) continue;
    std::uint64_t sized = 0;
    for (const FileChunk& chunk : *res->files) {
      for (const FileRecord& record : chunk.records) {
        if (record.logical == 256 * 1024) {
          ++sized;
          CHECK(record.parent == *first);
          CHECK(chunk.name(record) == "link");
        }
      }
    }
    CHECK(sized == 1);
  }
}

TEST_CASE("children come largest first") {
  const test::Fixture fx;
  const auto res = scan(fx.root(), ScanOptions{});
  REQUIRE(res);
  const auto children = res->children(0);
  REQUIRE(children.size() == 3);
  CHECK(res->dirs[children[0]].name.view() == "a");
  CHECK(res->dirs[children[1]].name.view() == "b");
  CHECK(res->dirs[children[2]].name.view() == "c");
}

}  // namespace
}  // namespace maior
