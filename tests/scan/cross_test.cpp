#include "scan/cross.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

#include "scan/scan.h"
#include "scan/walk.h"
#include "support/system.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

TEST_CASE("a --cross path is made absolute below the root and normal") {
  CHECK(cross_target("/r", "work") == fs::path("/r/work"));
  CHECK(cross_target("/r", "work/") == fs::path("/r/work"));
  CHECK(cross_target("/r", "./a/../work") == fs::path("/r/work"));
  CHECK(cross_target("/r", "/other/work/") == fs::path("/other/work"));
  CHECK(cross_target("/r", "/") == fs::path("/"));
}

TEST_CASE("only a path strictly below the root is inside it") {
  CHECK(strictly_inside("/r", "/r/work"));
  CHECK(strictly_inside("/", "/home"));
  CHECK_FALSE(strictly_inside("/r", "/r"));
  CHECK_FALSE(strictly_inside("/r", "/"));
  CHECK_FALSE(strictly_inside("/r", "/rr/work"));
  CHECK_FALSE(strictly_inside("/r/a", "/r/b"));
}

TEST_CASE("a folder is a mount point when the walk would not enter it") {
  const os::Entry same{.kind = os::Kind::dir, .dev = 7};
  const os::Entry other_device{.kind = os::Kind::dir, .dev = 8};
  // A bind mount of the same file system: only the mount flag shows it.
  const os::Entry flagged{.kind = os::Kind::dir, .dev = 7, .mount_point = true};
  const os::Entry file{.kind = os::Kind::file, .dev = 8};
  const os::Entry link{.kind = os::Kind::symlink, .dev = 7};
  CHECK(check_cross_entry(same, 7) == CrossCheck::not_mount_point);
  CHECK(check_cross_entry(other_device, 7) == CrossCheck::mount_point);
  CHECK(check_cross_entry(flagged, 7) == CrossCheck::mount_point);
  CHECK(check_cross_entry(file, 7) == CrossCheck::not_dir);
  CHECK(check_cross_entry(link, 7) == CrossCheck::not_dir);
}

TEST_CASE("a crossing is found by the folder that holds it and its name") {
  CrossPlan plan;
  plan.points.push_back(
      {.path = "/r/work", .name = "work", .parent_dev = 1, .parent_id = 10, .dev = 5});
  plan.points.push_back(
      {.path = "/r/a/work", .name = "work", .parent_dev = 1, .parent_id = 11, .dev = 6});
  plan.devices = {5, 6};
  CHECK(plan.find("work", 1, 10) == &plan.points[0]);
  CHECK(plan.find("work", 1, 11) == &plan.points[1]);
  // The same name in another folder, or on another device with the same inode number.
  CHECK(plan.find("work", 1, 12) == nullptr);
  CHECK(plan.find("work", 2, 10) == nullptr);
  CHECK(plan.find("Work", 1, 10) == nullptr);
  CHECK(plan.allows(5));
  CHECK(plan.allows(6));
  CHECK_FALSE(plan.allows(1));
}

TEST_CASE("hard links are grouped by device and inode: inode numbers repeat across file systems") {
  LinkSet links;
  links.add(1, 42, {.name = "a"});
  links.add(2, 42, {.name = "b"});
  links.add(1, 42, {.name = "c"});
  const auto groups = links.take();
  REQUIRE(groups.size() == 2);
  const auto sizes = groups[0].size() * groups[1].size();
  CHECK(sizes == 2);
}

TEST_CASE("the not entered line names the option, quoted for a shell when needed") {
  CHECK(cross_option("/home/me/work") == "--cross /home/me/work");
  CHECK(cross_option("/Volumes/My Disk") == "--cross '/Volumes/My Disk'");
  CHECK(cross_option("/a/it's") == "--cross '/a/it'\\''s'");
  CHECK(cross_option("/a/$x") == "--cross '/a/$x'");
  CHECK(not_entered_line("/home/me/work") ==
        "not scanned (other file systems): /home/me/work; add --cross /home/me/work to scan it");
}

TEST_CASE("no --cross path: an empty plan, without a look at the disk") {
  const CrossPlan plan = plan_crossings("/no/such/root", {});
  CHECK(plan.points.empty());
  CHECK(plan.devices.empty());
  CHECK(plan.warnings.empty());
}

TEST_CASE("a named mount point is entered on Linux", "[linux]") {
  MAIOR_ONLY_LINUX();
  if (!fs::is_directory("/dev/shm")) SKIP("no /dev/shm");
  const std::vector<std::string> cross{"shm"};
  const CrossPlan plan = plan_crossings("/dev", cross);
  if (!plan.warnings.empty()) SKIP(plan.warnings.front());
  REQUIRE(plan.points.size() == 1);
  CHECK(plan.points[0].path == fs::path("/dev/shm"));
  const auto result = scan("/dev", ScanOptions{.threads = 2, .cross = &plan});
  REQUIRE(result);
  for (const SkippedMount& mount : result->skipped_mounts) CHECK(mount.path != "/dev/shm");
}

}  // namespace
}  // namespace maior
