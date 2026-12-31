#include "removal/remove.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <filesystem>
#include <string>
#include <vector>

#include "support/disk_image.h"
#include "support/files.h"
#include "support/scanned_item.h"
#include "support/system.h"
#include "support/temp_dir.h"

namespace maior::removal {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;

using test::item_of;

struct Removed {
  RemoveReport report;
  std::uint64_t files = 0;
  std::uint64_t bytes = 0;
  std::vector<std::string> tops;
};

Removed remove_item(const TreeItem& item) {
  auto target = open_target(item, {});
  REQUIRE(target);
  RemoveCounters counters;
  Removed removed;
  removed.report = remove_target(
      *target, counters, [&](std::string_view name) { removed.tops.emplace_back(name); }, {});
  removed.files = counters.files.load();
  removed.bytes = counters.bytes.load();
  return removed;
}

fs::path canonical_temp(const test::TempDir& temp) { return fs::canonical(temp.path()); }

TEST_CASE("a nested folder goes, with its counts") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "t/a/b/c/f1", 5000);
  test::write_file(root / "t/a/f2", 100);
  test::write_file(root / "t/d/f3", 1);
  test::write_file(root / "keep", 10);
  std::uint64_t bytes = 0;
  for (const auto& entry : fs::recursive_directory_iterator(root / "t")) {
    bytes += test::allocated_bytes(entry.path());
  }
  bytes += test::allocated_bytes(root / "t");

  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.report.messages.empty());
  CHECK_FALSE(removed.report.stopped);
  CHECK(removed.files == 3);
  CHECK(removed.bytes == bytes);
  CHECK(std::ranges::is_permutation(removed.tops, std::vector<std::string>{"a", "d"}));
  CHECK_FALSE(fs::exists(root / "t"));
  CHECK(fs::exists(root / "keep"));
}

TEST_CASE("a single file goes") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "d/f", 3000);
  test::write_file(root / "d/g", 3000);
  const std::uint64_t bytes = test::allocated_bytes(root / "d/f");
  const Removed removed = remove_item(item_of(root, {"d", "f"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 1);
  CHECK(removed.bytes == bytes);
  CHECK(removed.tops.empty());
  CHECK_FALSE(fs::exists(root / "d/f"));
  CHECK(fs::exists(root / "d/g"));
}

TEST_CASE("links are removed, never followed") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "outside/file", 100);
  test::write_file(root / "outside/dir/inner", 100);
  test::write_file(root / "t/plain", 10);
  fs::create_symlink(root / "outside/file", root / "t/to-file");
  fs::create_directory_symlink(root / "outside/dir", root / "t/to-dir");
  fs::create_symlink("../outside", root / "t/relative");
  fs::create_symlink(root / "nowhere", root / "t/dangling");

  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 5);
  CHECK_FALSE(fs::exists(fs::symlink_status(root / "t")));
  CHECK(fs::is_regular_file(root / "outside/file"));
  CHECK(fs::is_regular_file(root / "outside/dir/inner"));
}

TEST_CASE("a link as the item itself goes, its target stays") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "outside/dir/inner", 100);
  fs::create_directory_symlink(root / "outside/dir", root / "link");
  const Removed removed = remove_item(item_of(root, {"link"}));
  CHECK(removed.report.errors == 0);
  CHECK_FALSE(fs::exists(fs::symlink_status(root / "link")));
  CHECK(fs::is_regular_file(root / "outside/dir/inner"));
}

TEST_CASE("a read-only file goes") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "t/ro", 100);
  fs::permissions(root / "t/ro", fs::perms::owner_read);
  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK_FALSE(fs::exists(root / "t"));
}

TEST_CASE("a folder without permission stays, the rest goes") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "t/locked/x", 100);
  test::write_file(root / "t/other", 100);
  test::write_file(root / "t/sub/y", 100);
  fs::permissions(root / "t/locked", fs::perms::none);

  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(test::file_mode(root / "t/locked") == 0);
  fs::permissions(root / "t/locked", fs::perms::owner_all);
  CHECK(removed.report.errors == 1);
  CHECK(removed.report.denied == 1);
  REQUIRE(removed.report.messages.size() == 1);
  CHECK_THAT(removed.report.messages[0], ContainsSubstring("t/locked"));
  CHECK_THAT(removed.report.messages[0], ContainsSubstring("ermission denied"));
  CHECK(removed.files == 2);
  CHECK(fs::exists(root / "t/locked/x"));
  CHECK_FALSE(fs::exists(root / "t/other"));
  CHECK_FALSE(fs::exists(root / "t/sub"));
}

TEST_CASE("a hard link goes, the other link keeps the data") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "keep/h2", 5000);
  fs::create_directories(root / "t");
  fs::create_hard_link(root / "keep/h2", root / "t/h1");
  const std::uint64_t dir_bytes = test::allocated_bytes(root / "t");
  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 1);
  // The data stays with the other link, so only the folder frees space.
  CHECK(removed.bytes == dir_bytes);
  CHECK(fs::file_size(root / "keep/h2") == 5000);
  CHECK(fs::hard_link_count(root / "keep/h2") == 1);
}

TEST_CASE("a path deeper than PATH_MAX goes") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  fs::create_directories(root / "deep");
  const std::string name(40, 'd');
  // Over PATH_MAX, under 2 * PATH_MAX: AppArmor (as in Docker) refuses longer paths.
  constexpr int kLevels = 150;
  int fd = ::open((root / "deep").c_str(), O_RDONLY | O_DIRECTORY);
  REQUIRE(fd >= 0);
  for (int level = 0; level < kLevels; ++level) {
    REQUIRE(::mkdirat(fd, name.c_str(), 0755) == 0);
    const int next = ::openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY);
    ::close(fd);
    REQUIRE(next >= 0);
    fd = next;
  }
  const int file = ::openat(fd, "leaf", O_WRONLY | O_CREAT, 0644);
  REQUIRE(file >= 0);
  ::close(file);
  ::close(fd);
  REQUIRE(kLevels * (name.size() + 1) > PATH_MAX);

  const Removed removed = remove_item(item_of(root, {"deep"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 1);
  CHECK_FALSE(fs::exists(root / "deep"));
}

TEST_CASE("odd bytes in names") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  const std::vector<std::string> names{"new\nline",
                                       "ctl\x01\x1b[31m\x7f",
                                       "e\u0301\u00e9",
                                       "-rf",
                                       " space ",
                                       "...",
                                       "\xe2\x80\xaetxt.exe",
                                       "*",
                                       "a\\b"};
  for (const std::string& name : names) test::write_file(root / "t" / name, 10);
  fs::create_directories(root / "t" / "dir\nwith\tbreaks" / "..x");
  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == names.size());
  CHECK_FALSE(fs::exists(root / "t"));
}

TEST_CASE("the removal stops on request") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  for (int i = 0; i < 10; ++i) test::write_file(root / "t" / std::to_string(i), 10);
  auto target = open_target(item_of(root, {"t"}), {});
  REQUIRE(target);
  std::stop_source stop;
  stop.request_stop();
  RemoveCounters counters;
  const RemoveReport report =
      remove_target(*target, counters, [](std::string_view) {}, stop.get_token());
  CHECK(report.stopped);
  CHECK(fs::exists(root / "t"));
}

Removed remove_keeping(const TreeItem& item, const std::vector<std::vector<std::string>>& kept) {
  KeepTree keep;
  for (const auto& names : kept) keep.add(names);
  auto target = open_target(item, {});
  REQUIRE(target);
  RemoveCounters counters;
  Removed removed;
  removed.report = remove_target(
      *target, counters, [&](std::string_view name) { removed.tops.emplace_back(name); }, {},
      &keep);
  removed.files = counters.files.load();
  removed.bytes = counters.bytes.load();
  return removed;
}

TEST_CASE("a kept item deep inside stays with the folders on the way") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "m/f0", 10);
  test::write_file(root / "m/a/f1", 10);
  test::write_file(root / "m/a/b/f2", 10);
  test::write_file(root / "m/a/b/c/f3", 10);
  test::write_file(root / "m/a/b/c/k/inside/f4", 10);
  test::write_file(root / "m/a/side/f5", 10);

  const Removed removed = remove_keeping(item_of(root, {"m"}), {{"a", "b", "c", "k"}});
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 5);
  CHECK(fs::exists(root / "m/a/b/c/k/inside/f4"));
  for (const char* gone : {"m/f0", "m/a/f1", "m/a/b/f2", "m/a/b/c/f3", "m/a/side"}) {
    CHECK_FALSE(fs::exists(root / gone));
  }
  std::vector<std::string> left;
  for (const auto& entry : fs::recursive_directory_iterator(root / "m")) {
    left.push_back(fs::relative(entry.path(), root / "m").generic_string());
  }
  std::ranges::sort(left);
  CHECK(left == std::vector<std::string>{"a", "a/b", "a/b/c", "a/b/c/k", "a/b/c/k/inside",
                                         "a/b/c/k/inside/f4"});
}

TEST_CASE("several kept items, a kept file, and a keep inside a keep") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "m/a/k1/x", 10);
  test::write_file(root / "m/a/y", 10);
  test::write_file(root / "m/b/kf", 10);
  test::write_file(root / "m/b/z", 10);
  test::write_file(root / "m/c/w", 10);

  KeepTree keep;
  keep.add(std::vector<std::string>{"a", "k1"});
  keep.add(std::vector<std::string>{"a", "k1", "x"});
  keep.add(std::vector<std::string>{"b", "kf"});
  REQUIRE(keep.find("a")->find("k1")->kept);
  CHECK(keep.find("a")->find("k1")->children.empty());

  const Removed removed = remove_keeping(item_of(root, {"m"}), {{"a", "k1"}, {"b", "kf"}});
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 3);
  CHECK(fs::exists(root / "m/a/k1/x"));
  CHECK(fs::exists(root / "m/b/kf"));
  CHECK_FALSE(fs::exists(root / "m/a/y"));
  CHECK_FALSE(fs::exists(root / "m/b/z"));
  CHECK_FALSE(fs::exists(root / "m/c"));
}

TEST_CASE("a keep above other keeps takes their place") {
  KeepTree keep;
  keep.add(std::vector<std::string>{"a", "b", "c"});
  keep.add(std::vector<std::string>{"a", "d"});
  keep.add(std::vector<std::string>{"a"});
  REQUIRE(keep.find("a"));
  CHECK(keep.find("a")->kept);
  CHECK(keep.find("a")->children.empty());
}

TEST_CASE("a kept item that is gone changes nothing, and a way entry that is a file stays") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "m/a/f", 10);
  test::write_file(root / "m/w", 10);
  const Removed removed =
      remove_keeping(item_of(root, {"m"}), {{"a", "gone"}, {"w", "was-a-folder"}});
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 1);
  CHECK_FALSE(fs::exists(root / "m/a/f"));
  CHECK(fs::exists(root / "m/a"));
  CHECK(fs::exists(root / "m/w"));
}

TEST_CASE("a folder without permission next to a kept item: an error, the kept item stays") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "m/locked/x", 10);
  test::write_file(root / "m/k", 10);
  test::write_file(root / "m/o", 10);
  fs::permissions(root / "m/locked", fs::perms::none);
  const Removed removed = remove_keeping(item_of(root, {"m"}), {{"k"}});
  fs::permissions(root / "m/locked", fs::perms::owner_all);
  CHECK(removed.report.errors == 1);
  CHECK(fs::exists(root / "m/k"));
  CHECK(fs::exists(root / "m/locked/x"));
  CHECK_FALSE(fs::exists(root / "m/o"));
}

// Gives the paths back the owner's permissions (and on macOS clears their flags) when the test
// ends, also after a failed check, so that the temp dir can go.
class Unlock {
 public:
  explicit Unlock(std::vector<fs::path> paths) : paths_(std::move(paths)) {}
  Unlock(const Unlock&) = delete;
  Unlock& operator=(const Unlock&) = delete;
  ~Unlock() {
    for (const fs::path& path : paths_) {
#if defined(__APPLE__)
      ::lchflags(path.c_str(), 0);
#endif
      ::chmod(path.c_str(), 0700);
    }
  }

 private:
  std::vector<fs::path> paths_;
};

TEST_CASE("a read-only folder inside the item goes, with its files") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  for (const char* name : {"a", "b", "c"}) test::write_file(root / "t/out/ro" / name, 100);
  test::write_file(root / "t/out/side", 100);
  const Unlock unlock({root / "t/out/ro"});
  test::set_file_mode(root / "t/out/ro", 0555);

  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.report.messages.empty());
  CHECK(removed.files == 4);
  CHECK_FALSE(fs::exists(root / "t"));
}

TEST_CASE("nested read-only folders go, also one that holds only folders") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "t/ro/mid/leaf/f1", 10);
  test::write_file(root / "t/ro/mid/leaf/f2", 10);
  test::write_file(root / "t/ro/mid/g", 10);
  fs::create_directories(root / "t/ro/empty");
  const Unlock unlock(
      {root / "t/ro/mid/leaf", root / "t/ro/mid", root / "t/ro/empty", root / "t/ro"});
  // ro holds only folders: its first failure is the removal of a folder in it.
  test::set_file_mode(root / "t/ro/mid/leaf", 0555);
  test::set_file_mode(root / "t/ro/mid", 0500);
  test::set_file_mode(root / "t/ro/empty", 0555);
  test::set_file_mode(root / "t/ro", 0555);

  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.report.messages.empty());
  CHECK(removed.files == 3);
  CHECK_FALSE(fs::exists(root / "t"));
}

TEST_CASE("the item itself read-only goes; its parent outside the item is not changed") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "p/t/f", 10);
  const auto parent_mode = test::file_mode(root / "p");
  const Unlock unlock({root / "p/t"});
  test::set_file_mode(root / "p/t", 0555);
  const Removed removed = remove_item(item_of(root, {"p", "t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 1);
  CHECK_FALSE(fs::exists(root / "p/t"));
  CHECK(test::file_mode(root / "p") == parent_mode);
}

TEST_CASE("a read-only folder outside the item is never changed") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "p/t/f", 10);
  test::write_file(root / "p/file", 10);
  const Unlock unlock({root / "p"});
  test::set_file_mode(root / "p", 0555);

  SECTION("a folder in it: its content goes, the folder stays") {
    const Removed removed = remove_item(item_of(root, {"p", "t"}));
    CHECK(removed.report.errors == 1);
    CHECK(removed.report.denied == 1);
    REQUIRE(removed.report.messages.size() == 1);
    CHECK(removed.report.messages[0] == "t: permission denied; left as it is");
    CHECK(removed.files == 1);
    CHECK(fs::exists(root / "p/t"));
    CHECK_FALSE(fs::exists(root / "p/t/f"));
  }
  SECTION("a file in it stays") {
    const Removed removed = remove_item(item_of(root, {"p", "file"}));
    CHECK(removed.report.errors == 1);
    CHECK(removed.report.denied == 1);
    CHECK(removed.files == 0);
    CHECK(fs::exists(root / "p/file"));
  }
  CHECK(test::file_mode(root / "p") == 0555);
}

TEST_CASE("a read-only folder reached through a link in the item is not changed") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "outside/ro/f", 10);
  test::write_file(root / "t/own", 10);
  fs::create_directory_symlink(root / "outside/ro", root / "t/link");
  const Unlock unlock({root / "outside/ro"});
  test::set_file_mode(root / "outside/ro", 0555);

  const Removed removed = remove_item(item_of(root, {"t"}));
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 2);
  CHECK_FALSE(fs::exists(fs::symlink_status(root / "t")));
  CHECK(fs::exists(root / "outside/ro/f"));
  CHECK(test::file_mode(root / "outside/ro") == 0555);
}

TEST_CASE("a read-only folder on the way to a kept item gets its mode back") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "m/ro/x", 10);
  test::write_file(root / "m/ro/y", 10);
  test::write_file(root / "m/ro/k/inside", 10);
  test::write_file(root / "m/ro/kro/inside", 10);
  test::write_file(root / "m/z", 10);
  const auto kept_mode = test::file_mode(root / "m/ro/k");
  const Unlock unlock({root / "m/ro/k", root / "m/ro/kro", root / "m/ro"});
  test::set_file_mode(root / "m/ro/kro", 0555);
  test::set_file_mode(root / "m/ro", 0555);

  const Removed removed = remove_keeping(item_of(root, {"m"}), {{"ro", "k"}, {"ro", "kro"}});
  CHECK(removed.report.errors == 0);
  CHECK(removed.files == 3);
  CHECK_FALSE(fs::exists(root / "m/ro/x"));
  CHECK_FALSE(fs::exists(root / "m/ro/y"));
  CHECK_FALSE(fs::exists(root / "m/z"));
  CHECK(fs::exists(root / "m/ro/k/inside"));
  CHECK(fs::exists(root / "m/ro/kro/inside"));
  CHECK(test::file_mode(root / "m/ro") == 0555);
  CHECK(test::file_mode(root / "m/ro/kro") == 0555);
  CHECK(test::file_mode(root / "m/ro/k") == kept_mode);
}

TEST_CASE("a locked file stays with its reason; its read-only folder gets its mode back",
          "[macos]") {
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  test::write_file(root / "t/ro/locked", 10);
  test::write_file(root / "t/ro/other", 10);
  test::write_file(root / "t/open/locked", 10);
  test::write_file(root / "t/open/other", 10);
  const auto open_mode = test::file_mode(root / "t/open");
  const Unlock unlock({root / "t/ro/locked", root / "t/open/locked", root / "t/ro"});
#if defined(__APPLE__)
  if (::chflags((root / "t/ro/locked").c_str(), UF_IMMUTABLE) != 0 ||
      ::chflags((root / "t/open/locked").c_str(), UF_IMMUTABLE) != 0) {
    SKIP("the user immutable flag cannot be set here");
  }
#endif
  test::set_file_mode(root / "t/ro", 0555);

  const Removed removed = remove_item(item_of(root, {"t"}));
  // One error for each locked file: the retry after the mode change is made once, not again.
  CHECK(removed.report.errors == 2);
  CHECK(removed.report.locked == 2);
  CHECK(removed.report.denied == 0);
  CHECK(removed.files == 2);
  CHECK(std::ranges::is_permutation(
      removed.report.messages, std::vector<std::string>{"t/ro/locked: locked; left as it is",
                                                        "t/open/locked: locked; left as it is"}));
  CHECK(causes(removed.report) == "locked: 2");
  CHECK(fs::exists(root / "t/ro/locked"));
  CHECK(fs::exists(root / "t/open/locked"));
  CHECK_FALSE(fs::exists(root / "t/ro/other"));
  CHECK_FALSE(fs::exists(root / "t/open/other"));
  CHECK(test::file_mode(root / "t/ro") == 0555);
  CHECK(test::file_mode(root / "t/open") == open_mode);
}

// Only a folder of the user gets the owner's bits; "/" belongs to root (and has them anyway).
TEST_CASE("a folder of another user is not changed", "[posix]") {
  if (::geteuid() == 0) SKIP("runs as root");
  const auto dir = os::Dir::open("/");
  REQUIRE(dir);
  const unsigned before = test::file_mode("/");
  const auto added = dir->add_owner_write();
  REQUIRE(added);
  CHECK_FALSE(added->own);
  CHECK_FALSE(added->old_mode);
  CHECK(test::file_mode("/") == before);
}

TEST_CASE("the causes of errors in plain words") {
  CHECK(causes(RemoveReport{}).empty());
  CHECK(causes(RemoveReport{.errors = 3}).empty());
  CHECK(causes(RemoveReport{.errors = 5, .denied = 4}) == "permission denied: 4");
  CHECK(causes(RemoveReport{.errors = 5, .denied = 4, .locked = 1}) ==
        "permission denied: 4, locked: 1");
}

TEST_CASE("the removal enters only directories of the same device") {
  const os::Entry dir{.kind = os::Kind::dir, .dev = 5};
  CHECK(may_enter(5, dir));
  CHECK_FALSE(may_enter(6, dir));
  os::Entry mount = dir;
  mount.mount_point = true;
  CHECK_FALSE(may_enter(5, mount));
  const os::Entry link{.kind = os::Kind::symlink, .dev = 5};
  CHECK_FALSE(may_enter(5, link));
  const os::Entry file{.kind = os::Kind::file, .dev = 5};
  CHECK_FALSE(may_enter(5, file));
}

// A mount point that a scan crossed with --cross is in the tree with its content. The delete
// still stays on the file system of the root: through the folder that holds the mount point
// nothing across it goes, and a place across it is refused.
TEST_CASE("the delete does not go across a mount point that the scan crossed", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir temp;
  const fs::path root = canonical_temp(temp);
  const fs::path mnt = root / "t/mnt";
  fs::create_directories(mnt);
  test::write_file(root / "t/own.bin", 100);
  const auto attached = test::MountedImage::attach(root / "img.dmg", mnt);
  if (!attached) SKIP("hdiutil could not create or attach a disk image");
  const test::MountedImage mounted(*attached);
  test::write_file(mnt / "inside.bin", 1000);
  test::write_file(mnt / "sub/deep.bin", 2000);

  SECTION("a place inside the crossed file system is refused") {
    for (const std::vector<std::string>& names :
         {std::vector<std::string>{"t", "mnt", "inside.bin"},
          std::vector<std::string>{"t", "mnt", "sub"}}) {
      const auto target = open_target(item_of(root, names), {});
      REQUIRE_FALSE(target);
      CHECK(target.error().error == CheckError::protected_item);
      CHECK(target.error().message ==
            "t/mnt is on another file system (a mount point); the delete does not go across it");
    }
    const auto point = open_target(item_of(root, {"t", "mnt"}), {});
    REQUIRE_FALSE(point);
    CHECK(point.error().error == CheckError::protected_item);
    CHECK_THAT(point.error().message, ContainsSubstring("is a mount point"));
  }

  SECTION("the folder that holds it loses only what is on its own file system") {
    const Removed removed = remove_item(item_of(root, {"t"}));
    CHECK(removed.report.errors == 1);
    REQUIRE(removed.report.messages.size() == 1);
    CHECK_THAT(removed.report.messages[0], ContainsSubstring("mnt"));
    CHECK_THAT(removed.report.messages[0], ContainsSubstring("a mount point or another volume"));
    CHECK_FALSE(fs::exists(root / "t/own.bin"));
    CHECK(fs::exists(mnt / "inside.bin"));
    CHECK(fs::exists(mnt / "sub/deep.bin"));
    CHECK(removed.files == 1);
  }
}

}  // namespace
}  // namespace maior::removal
