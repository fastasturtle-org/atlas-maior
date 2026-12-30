#include "removal/protection.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>

#include "removal/target.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::removal {
namespace {

const Places kPlaces{.root = "/Users/me/work", .home = "/Users/me"};

bool kept(std::string_view path, const Places& places = kPlaces) {
  return protected_reason(path, places).has_value();
}

TEST_CASE("the system places and the home folder are protected") {
  CHECK(kept("/"));
  for (const std::string_view top : {"/Users", "/Applications", "/System", "/Library", "/private",
                                     "/tmp", "/Volumes", "/usr", "/opt"}) {
    CHECK(kept(top));
  }
  CHECK(kept("/Users/me"));
  CHECK(kept("/Users/me/"));
  CHECK(kept("/Users/me/Library"));
  CHECK(kept("/Users/me/work"));
  CHECK(*protected_reason("/Users/me/work", kPlaces) == "the scanned folder");
  CHECK(*protected_reason("/Users/me", kPlaces) == "the home folder");
}

TEST_CASE("items inside protected places may go") {
  CHECK_FALSE(kept("/Users/me/work/a"));
  CHECK_FALSE(kept("/Users/me/Library/Caches"));
  CHECK_FALSE(kept("/Users/me/Downloads"));
  CHECK_FALSE(kept("/Users/other"));
  CHECK_FALSE(kept("/private/tmp/x"));
  CHECK_FALSE(kept("/Users/me/Library2"));
  CHECK_FALSE(kept("/Users/meLibrary"));
  CHECK_FALSE(kept("/Users/me/work/..odd"));
}

TEST_CASE("a folder that holds the home folder is protected wherever home is") {
  const Places places{.root = "/Volumes/x", .home = "/Volumes/x/home/me"};
  CHECK(kept("/Volumes/x/home", places));
  CHECK(*protected_reason("/Volumes/x/home", places) == "a folder that holds the home folder");
  CHECK(kept("/Volumes/x/home/", places));
  CHECK_FALSE(kept("/Volumes/x/home/other", places));
  CHECK_FALSE(kept("/Volumes/x/home/me/dev", places));
  CHECK(kept("/System/Volumes/Data/Volumes/x/home", places));
}

TEST_CASE("the data volume spelling is protected the same way") {
  CHECK(kept("/System/Volumes/Data/Users"));
  CHECK(kept("/System/Volumes/Data/Users/me"));
  CHECK(kept("/System/Volumes/Data/Users/me/Library"));
  CHECK(kept("/System/Volumes/Data/Applications"));
  CHECK(kept("/System/Volumes/Data"));
  CHECK_FALSE(kept("/System/Volumes/Data/Users/me/Downloads"));
}

TEST_CASE("a path that is not plain is refused") {
  CHECK(kept(""));
  CHECK(kept("relative/path"));
  CHECK(kept("/Users/me/work/../.."));
  CHECK(kept("/Users/me/./work/a"));
  CHECK(kept("/Users//me/work/a"));
}

TEST_CASE("without a known home only the other rules apply") {
  const Places places{.root = "/r", .home = ""};
  CHECK(kept("/r", places));
  CHECK(kept("/Users", places));
  CHECK_FALSE(kept("/Users/me/Library", places));
  CHECK_FALSE(kept("/r/a", places));
}

TEST_CASE("drive children require verification", "[windows]") {
  const Places drive{.root = "C:/", .home = "C:/Users/me"};
  CHECK(drive_child("C:/Projects", drive));
  CHECK_FALSE(drive_child("C:/", drive));
  CHECK_FALSE(drive_child("C:/Projects/test", drive));
  CHECK_FALSE(drive_child("D:/Projects", drive));
  CHECK_FALSE(drive_child("C:/..", drive));
  CHECK(protected_reason("C:/Projects", drive));
  CHECK_FALSE(protected_reason("C:/Projects", drive, Ownership::verified));
  CHECK(protected_reason("C:/Users", drive, Ownership::verified));
  CHECK(protected_reason("C:/", drive, Ownership::verified));
  CHECK(protected_reason("D:/Projects", drive, Ownership::verified));
  CHECK(protected_reason("C:/Projects", {.root = "C:/Projects"}, Ownership::verified));
  CHECK(protected_reason("/tmp", {.root = "/"}, Ownership::verified));
}

TEST_CASE("Windows drive child refusals distinguish ownership from unverifiable items",
          "[windows]") {
  using os::DriveRefusal;
  CHECK(drive_refusal(DriveRefusal::other_owner) == "a folder owned by another user or group");
  CHECK(drive_refusal(DriveRefusal::unverified) == "an unverified item at the root of the drive");
  CHECK(drive_refusal(DriveRefusal::file) == "a file at the root of the drive");
  CHECK(drive_refusal(DriveRefusal::reserved_name) ==
        "an unverified item at the root of the drive");
  CHECK(drive_refusal(DriveRefusal::reserved_name, os::Kind::symlink) ==
        "an unverified item at the root of the drive");
}

TEST_CASE("Windows drive files with reserved names are still files", "[windows]") {
  const test::TempDir temp;
  const auto dir = os::Dir::open(temp.path());
  REQUIRE(dir);
  std::filesystem::create_directory(temp.path() / "Windows");
  test::write_text(temp.path() / "Recovery", "keep");
  for (const std::string name : {"Windows", "Recovery"}) {
    const auto checked = dir->owned_folder_at(name);
    REQUIRE_FALSE(checked);
    REQUIRE(checked.error() == os::DriveRefusal::reserved_name);
    const auto entry = dir->stat_at(name);
    REQUIRE(entry);
    CHECK(drive_refusal(checked.error(), entry->kind) ==
          (name == "Windows" ? "a reserved system folder" : "a file at the root of the drive"));
  }
}

TEST_CASE("a Windows drive review never transfers to another folder, owner or account",
          "[windows]") {
  const os::DriveReview approved{
      {7, 123}, 133'779'841'990'107'401, "S-1-5-21-1-2-3-1001", "S-1-5-32-544"};
  const std::array other_ids{os::FileIdentity{8, 123}, os::FileIdentity{7, 55}};
  CHECK(matches_drive_review(approved, approved, other_ids));
  const std::array with_alias{other_ids[0], approved.identity, other_ids[1]};
  CHECK_FALSE(matches_drive_review(approved, approved, with_alias));
  auto changed = approved;
  ++changed.identity.file_id;
  CHECK_FALSE(matches_drive_review(approved, changed, other_ids));
  changed = approved;
  ++changed.identity.dev;
  CHECK_FALSE(matches_drive_review(approved, changed, other_ids));
  changed = approved;
  ++changed.creation_ticks;
  CHECK_FALSE(matches_drive_review(approved, changed, other_ids));
  changed = approved;
  changed.owner_sid = "S-1-5-21-1-2-3-1002";
  CHECK_FALSE(matches_drive_review(approved, changed, other_ids));
  changed = approved;
  changed.account_sid = "S-1-5-21-1-2-3-1002";
  CHECK_FALSE(matches_drive_review(approved, changed, other_ids));
  changed.owner_sid = changed.account_sid;
  CHECK_FALSE(matches_drive_review(changed, changed, other_ids));
  CHECK_FALSE(matches_drive_review({}, {}, {}));
}

TEST_CASE("drive review never accepts another root, the scan root, a child path or a file") {
  const Places drive{"C:/", "C:/Home/Person"};
  for (const auto* path : {"C:/", "C:/Home", "C:/Home/Person", "C:/Data/files", "D:/Data", "C:/..",
                           "/tmp", "C://Data", "relative"})
    CHECK_FALSE(drive_review_at(path, drive));
  const test::TempDir temp;
  const Places subtree{temp.path().generic_string(), ""};
  test::write_text(temp.path() / "data/item", "untouched");
  CHECK_FALSE(drive_review_at(subtree.root + "/data", subtree));
  const os::DriveReview review{{7, 123}, 12345, "S-1-5-21-1-2-3-1001", "S-1-5-32-544"};
  TreeItem item{.root = subtree.root,
                .names = {"data"},
                .dir = true,
                .folder = review.identity,
                .parents = {{7, 10}}};
  for (const bool removal : {false, true}) {
    CHECK_FALSE(open_reviewed_target(item, subtree, review, removal));
    CHECK_FALSE(open_reviewed_target(item, drive, review, removal));
    auto file = item;
    file.root = drive.root;
    file.dir = false;
    CHECK_FALSE(open_reviewed_target(file, drive, review, removal));
    auto wrong = item;
    wrong.root = drive.root;
    ++wrong.folder->file_id;
    CHECK_FALSE(open_reviewed_target(wrong, drive, review, removal));
  }
  CHECK(test::read_text(temp.path() / "data/item") == "untouched");
}

TEST_CASE("a scan of the whole disk keeps its root") {
  const Places places{.root = "/", .home = "/Users/me"};
  CHECK(kept("/", places));
  CHECK_FALSE(kept("/Users/me/x", places));
}

}  // namespace
}  // namespace maior::removal
