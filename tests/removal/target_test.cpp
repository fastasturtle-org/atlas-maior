#include "removal/target.h"

#include <sys/stat.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <filesystem>
#include <string>
#include <vector>

#include "support/files.h"
#include "support/scanned_item.h"
#include "support/system.h"
#include "support/temp_dir.h"

namespace maior::removal {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;

using test::item_of;

TEST_CASE("a file and a folder that match the tree are found") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/b/f", 300);
  const auto file = open_target(item_of(root, {"a", "b", "f"}), {});
  REQUIRE(file);
  CHECK(file->name() == "f");
  CHECK_FALSE(file->dir());
  CHECK(file->entry().logical == 300);
  const auto item = item_of(root, {"a", "b"});
  const auto dir = open_target(item, {});
  REQUIRE(dir);
  CHECK(dir->dir());
  CHECK(still_same(*dir, item));
}

TEST_CASE("a file that changed since the scan is refused") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "f", 300);
  test::set_modified_time(root / "f", 1'000'000'000);
  TreeItem item = item_of(root, {"f"});

  TreeItem bigger = item;
  bigger.logical = 301;
  const auto size = open_target(bigger, {});
  REQUIRE_FALSE(size);
  CHECK(size.error().error == CheckError::changed);
  CHECK_THAT(size.error().message, ContainsSubstring("changed since the scan"));

  TreeItem older = item;
  older.modified = 999'999'999;
  CHECK_FALSE(open_target(older, {}));

  TreeItem unknown_time = item;
  unknown_time.modified.reset();
  CHECK(open_target(unknown_time, {}));

  TreeItem as_dir = item;
  as_dir.dir = true;
  CHECK_FALSE(open_target(as_dir, {}));
}

TEST_CASE("a later hard link has size 0 in the tree") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "h1", 300);
  fs::create_hard_link(root / "h1", root / "h2");
  TreeItem item = item_of(root, {"h2"});
  item.logical = 0;
  CHECK(open_target(item, {}));
  fs::remove(root / "h1");
  CHECK_FALSE(open_target(item, {}));
}

TEST_CASE("a folder on the way that became a link is refused") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/f", 300);
  const TreeItem item = item_of(root, {"a", "f"});
  fs::rename(root / "a", root / "copy");
  fs::create_directory_symlink(root / "copy", root / "a");
  const auto target = open_target(item, {});
  REQUIRE_FALSE(target);
  CHECK(target.error().error == CheckError::changed);
  CHECK(fs::exists(root / "copy/f"));
}

TEST_CASE("an item that is gone is refused") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "f", 300);
  const TreeItem item = item_of(root, {"f"});
  fs::remove(root / "f");
  const auto target = open_target(item, {});
  REQUIRE_FALSE(target);
  CHECK_THAT(target.error().message, ContainsSubstring("is gone"));
}

TEST_CASE("a folder swapped after the check is not the same") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "t/f", 300);
  const auto item = item_of(root, {"t"});
  const auto target = open_target(item, {});
  REQUIRE(target);
  fs::rename(root / "t", root / "t2");
  fs::create_directories(root / "t");
  const auto same = still_same(*target, item);
  REQUIRE_FALSE(same);
  CHECK_THAT(same.error().message, ContainsSubstring("replaced"));
}

TEST_CASE("a protected folder under another name is refused", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  fs::create_directories(root / "home/Library");
  fs::create_directories(root / "scan");
  const auto ids = protected_identities(
      {.root = (root / "scan").generic_string(), .home = (root / "home").generic_string()});
  CHECK(std::ranges::find(ids, *os::identity_of("/")) != ids.end());
  CHECK(std::ranges::find(ids, *os::identity_of("/private/tmp")) != ids.end());
  CHECK(std::ranges::find(ids, *os::identity_of((root / "home/Library").generic_string())) !=
        ids.end());

  const auto target = open_target(item_of(root, {"home", "Library"}), ids);
  REQUIRE_FALSE(target);
  CHECK(target.error().error == CheckError::protected_item);
}

TEST_CASE("a folder that holds the home folder is refused under another name") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  fs::create_directories(root / "vol/users/me/Library");
  const auto ids = protected_identities(
      {.root = (root / "vol").generic_string(), .home = (root / "vol/users/me").generic_string()});
  CHECK(std::ranges::find(ids, *os::identity_of((root / "vol/users").generic_string())) !=
        ids.end());
  const auto target = open_target(item_of(root, {"vol", "users"}), ids);
  REQUIRE_FALSE(target);
  CHECK(target.error().error == CheckError::protected_item);
}

TEST_CASE("a mount point is refused") {
  // /dev is the mount point of devfs on every Mac; nothing is removed here.
  const TreeItem item = item_of("/", {"dev"});
  const auto target = open_target(item, {});
  REQUIRE_FALSE(target);
  CHECK(target.error().error == CheckError::protected_item);
  CHECK_THAT(target.error().message, ContainsSubstring("mount point"));
}

TEST_CASE("the tree must name an item below the root") {
  const TreeItem root{.root = "/tmp", .names = {}, .dir = true};
  const auto target = open_target(root, {});
  REQUIRE_FALSE(target);
  CHECK(target.error().error == CheckError::protected_item);
}

TEST_CASE("disk and tree agree on files and folders") {
  const os::Entry file{.kind = os::Kind::file, .link_count = 1, .logical = 10, .modified = 5};
  const TreeItem tree_file{.dir = false, .logical = 10, .modified = 5};
  CHECK(matches_tree(file, tree_file));
  os::Entry link = file;
  link.kind = os::Kind::symlink;
  CHECK(matches_tree(link, tree_file));
  const os::Entry dir{.kind = os::Kind::dir, .dev = 7, .file_id = 13};
  CHECK_FALSE(matches_tree(dir, tree_file));
  CHECK_FALSE(matches_tree(dir, TreeItem{.dir = true}));
  CHECK(matches_tree(dir, TreeItem{.dir = true, .folder = os::FileIdentity{7, 13}}));
  CHECK_FALSE(matches_tree(dir, TreeItem{.dir = true, .folder = os::FileIdentity{8, 13}}));
  CHECK_FALSE(matches_tree(dir, TreeItem{.dir = true, .folder = os::FileIdentity{7, 14}}));
  CHECK_FALSE(matches_tree(file, TreeItem{.dir = true}));
}

}  // namespace
}  // namespace maior::removal
