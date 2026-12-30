#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <vector>

#include "scan/cross.h"
#include "scan/scan.h"
#include "support/disk_image.h"
#include "support/files.h"
#include "support/system.h"
#include "support/temp_dir.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

// [posix]: a symbolic link counts the length of its target; windows_test.cpp has the junction.
TEST_CASE("a symbolic link to a large directory is not followed", "[posix]") {
  const test::TempDir outside;
  test::write_file(outside.path() / "big.bin", 2 * 1024 * 1024);
  const test::TempDir t;
  test::write_file(t.path() / "small.bin", 3);
  fs::create_directory_symlink(outside.path(), t.path() / "link");

  const auto res = scan(t.path(), ScanOptions{});
  REQUIRE(res);
  const Totals root = res->root().total;
  CHECK(root.files == 2);  // small.bin and the link itself
  CHECK(root.dirs == 0);
  // The link counts its own size, not the 2 MiB behind it.
  CHECK(root.logical == 3 + outside.path().generic_string().size());
  CHECK(root.allocated < 1024 * 1024);
}

TEST_CASE("the content of a mount point is not counted", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir work;
  const auto tree = work.path() / "tree";
  const auto mount_point = tree / "mnt";
  fs::create_directories(mount_point);
  test::write_file(tree / "own.bin", 5);
  const auto attached = test::MountedImage::attach(work.path() / "img.dmg", mount_point);
  if (!attached) SKIP("hdiutil could not create or attach a disk image");
  const test::MountedImage mounted(*attached);
  test::write_file(mount_point / "inside.bin", 1024 * 1024);

  const auto res = scan(tree, ScanOptions{});
  REQUIRE(res);
  const Totals root = res->root().total;
  CHECK(root.files == 1);  // only own.bin
  CHECK(root.logical == 5);
  CHECK(root.dirs == 0);
  CHECK(res->errors.empty());
  REQUIRE(res->skipped_mounts.size() == 1);
  CHECK(res->skipped_mounts[0].path == mount_point);
  CHECK(res->skipped_mounts[0].name == "mnt");
  CHECK(res->skipped_mounts[0].parent == 0);
}

std::vector<fs::path> skipped_paths(const ScanResult& result) {
  std::vector<fs::path> paths;
  for (const SkippedMount& mount : result.skipped_mounts) paths.push_back(mount.path);
  return paths;
}

ScanResult scan_crossing(const fs::path& root, const std::vector<std::string>& cross,
                         std::vector<std::string>* warnings = nullptr) {
  const CrossPlan plan = plan_crossings(root, cross);
  if (warnings != nullptr) *warnings = plan.warnings;
  auto result = scan(root, ScanOptions{.threads = 4, .file_mode = true, .cross = &plan});
  REQUIRE(result);
  return std::move(*result);
}

// Two images side by side: tree/mnt and tree/sub/other (macOS does not let a user mount an image
// inside another one). One setup for all checks, as each attach takes a while.
TEST_CASE("the scan enters only the mount points named with --cross", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir work;
  const fs::path tree = fs::canonical(work.path()) / "tree";
  const fs::path mnt = tree / "mnt";
  const fs::path other = tree / "sub/other";
  fs::create_directories(mnt);
  fs::create_directories(other);
  test::write_file(tree / "own.bin", 5);
  const auto attached = test::MountedImage::attach(work.path() / "one.dmg", mnt);
  if (!attached) SKIP("hdiutil could not create or attach a disk image");
  const test::MountedImage mnt_mount(*attached);
  const auto other_attached = test::MountedImage::attach(work.path() / "two.dmg", other);
  if (!other_attached) SKIP("hdiutil could not attach a second disk image");
  const test::MountedImage other_mount(*other_attached);
  test::write_file(mnt / "a.bin", 1000);
  test::write_file(mnt / "sub/b.bin", 3000);
  // A hard link pair inside the image counts once.
  test::write_file(mnt / "linked.bin", 7000);
  fs::create_hard_link(mnt / "linked.bin", mnt / "sub/linked-too.bin");
  test::write_file(other / "deep.bin", 11);

  const ScanResult plain = scan_crossing(tree, {});
  CHECK(plain.root().total.files == 1);
  CHECK(plain.root().total.dirs == 1);  // sub
  CHECK(skipped_paths(plain) == std::vector<fs::path>{mnt, other});

  std::vector<std::string> warnings;
  const ScanResult one = scan_crossing(tree, {"mnt"}, &warnings);
  CHECK(warnings.empty());
  CHECK(one.errors.empty());
  // own.bin, a.bin, b.bin and the two links; sub, mnt, mnt/sub.
  CHECK(one.root().total.files == 5);
  CHECK(one.root().total.dirs == 3);
  CHECK(one.root().total.logical == 5 + 1000 + 3000 + 7000);
  CHECK(skipped_paths(one) == std::vector<fs::path>{other});
  REQUIRE(one.files);
  std::uint64_t counted_links = 0;
  for (const FileChunk& chunk : *one.files) {
    for (const FileRecord& record : chunk.records) {
      const std::string_view name = chunk.name(record);
      if (name.starts_with("linked")) counted_links += record.logical;
    }
  }
  CHECK(counted_links == 7000);

  const ScanResult both = scan_crossing(tree, {mnt.generic_string(), "sub/other/"}, &warnings);
  CHECK(warnings.empty());
  CHECK(both.root().total.files == 6);
  CHECK(both.root().total.dirs == 4);
  CHECK(both.root().total.logical == 5 + 1000 + 3000 + 7000 + 11);
  CHECK(both.skipped_mounts.empty());

  // A crossed mount point is known by the folder that holds it, not by its name only.
  fs::create_directories(tree / "sub/mnt");
  const ScanResult same_name = scan_crossing(tree, {"mnt"}, &warnings);
  CHECK(same_name.root().total.files == 5);
  CHECK(skipped_paths(same_name) == std::vector<fs::path>{other});
}

TEST_CASE("a --cross path that cannot be used gives a warning, and the scan goes on") {
  const test::TempDir work;
  const fs::path root = fs::canonical(work.path());
  test::write_file(root / "tree/file.bin", 10);
  fs::create_directories(root / "tree/plain");
  fs::create_directories(root / "outside");
  std::vector<std::string> warnings;
  const ScanResult result = scan_crossing(
      root / "tree",
      {"plain", "file.bin", "missing", (root / "outside").generic_string(), "..", "."}, &warnings);
  CHECK(result.root().total.files == 1);
  REQUIRE(warnings.size() == 6);
  CHECK(warnings[0] ==
        "--cross plain: not a mount point; the scan enters it without --cross; "
        "not used");
  CHECK(warnings[1] == "--cross file.bin: not a folder; not used");
  CHECK(warnings[2] == "--cross missing: no such folder; not used");
  CHECK(warnings[3].ends_with(": not inside the scanned folder " +
                              (root / "tree").generic_string() + "; not used"));
  CHECK(warnings[4].starts_with("--cross ..: not inside"));
  CHECK(warnings[5].starts_with("--cross .: not inside"));
}

}  // namespace
}  // namespace maior
