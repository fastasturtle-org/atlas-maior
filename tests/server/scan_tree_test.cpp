#include "server/scan_tree.h"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "query/node.h"
#include "query/treemap.h"
#include "scan/os.h"
#include "server/system.h"
#include "support/disk_image.h"
#include "support/files.h"
#include "support/fixture.h"
#include "support/sample_tree.h"
#include "support/system.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

TEST_CASE("a rescan never repeats a request for the NTFS helper") {
  const test::TempDir temp;
  // This binary is not the adjacent product CLI. The first call cannot launch UAC.
  auto run = disk_scanner(1, {}, ScanReader::mft);
  ScanProgress first;
  const auto initial = run(fs::canonical(temp.path()).generic_string(), first, {});
  REQUIRE(initial);
  CHECK_FALSE(initial->mft);
  CHECK_FALSE(initial->fallback.empty());
  ScanProgress second;
  const auto again = run(fs::canonical(temp.path()).generic_string(), second, {});
  REQUIRE(again);
  CHECK_FALSE(again->mft);
  CHECK(again->fallback.empty());
}

TEST_CASE("read error samples retain complete paths and distinguish access failures") {
  const std::vector<ScanError> errors{
      {.kind = ErrorKind::read_dir,
       .path = "demo/private",
       .error = std::make_error_code(std::errc::permission_denied)},
      {.kind = ErrorKind::entry,
       .path = "demo/moved",
       .error = std::make_error_code(std::errc::no_such_file_or_directory)},
      {.kind = ErrorKind::entry,
       .path = "demo/restricted",
       .error = std::make_error_code(std::errc::operation_not_permitted)}};
  const auto sample = read_error_sample(errors);
  REQUIRE(sample.size() == 3);
  CHECK(sample[0].path == "demo/private");
  CHECK(sample[0].listing);
  CHECK(sample[0].denied);
  CHECK_FALSE(sample[1].listing);
  CHECK_FALSE(sample[1].denied);
  CHECK(sample[2].denied);
}

TEST_CASE("read error samples stop at 20 paths or 4096 path bytes") {
  CHECK(read_error_sample({}).empty());
  std::vector<ScanError> errors(50, ScanError{.path = "demo/folder"});
  CHECK(read_error_sample(errors).size() == 20);
  errors[0].path = std::string(4095, 'x');
  errors[1].path = "y";
  errors[2].path = "z";
  const auto full = read_error_sample(errors);
  REQUIRE(full.size() == 2);
  CHECK(full.back().path == "y");
  errors[1].path = "yz";
  CHECK(read_error_sample(errors).size() == 1);
  errors[0].path = std::string(4097, 'x');
  CHECK(read_error_sample(errors).empty());
}

TEST_CASE("a real read error disappears after access is restored", "[posix]") {
  const test::TempDir temp;
  const auto root = fs::absolute(temp.path());
  const auto folder = root / "private";
  test::write_text(folder / "notes", "example");
  const auto original = test::file_mode(folder);
  const auto scanner = disk_scanner(1);
  ScanProgress first;
  test::set_file_mode(folder, 0);
  const auto denied = scanner(root.generic_string(), first, {});
  test::set_file_mode(folder, original);
  REQUIRE(denied);
  CHECK(denied->errors == 1);
  CHECK(denied->denied == 1);
  REQUIRE(denied->read_errors.size() == 1);
  CHECK(denied->read_errors[0].listing);
  CHECK(denied->read_errors[0].denied);
  CHECK(denied->read_errors[0].path == folder.generic_string());
  ScanProgress next;
  const auto allowed = scanner(root.generic_string(), next, {});
  REQUIRE(allowed);
  CHECK(allowed->errors == 0);
  CHECK(allowed->read_errors.empty());
  CHECK(allowed->tree.files(tree::kRoot) == 1);
}

TEST_CASE("the tree of a file-mode scan has the totals of the scan") {
  const test::Fixture fixture;
  auto result = scan(fixture.root(), ScanOptions{.threads = 3, .file_mode = true});
  REQUIRE(result);
  const Totals totals = result->root().total;
  const std::size_t dirs = result->dirs.size();
  const tree::Tree tree = tree_from_scan(std::move(*result));

  CHECK(tree.size() == dirs + fixture.files);
  CHECK(tree.allocated(tree::kRoot) == totals.allocated);
  CHECK(tree.logical(tree::kRoot) == totals.logical);
  CHECK(tree.files(tree::kRoot) == totals.files);
  CHECK(tree.dirs(tree::kRoot) == totals.dirs);
  CHECK(tree.name(tree::kRoot) == fixture.root().generic_string());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const tree::NodeRef node(i);
    if (tree.is_dir(node)) {
      REQUIRE(tree.folder_identity(node));
      CHECK(tree.folder_identity(node) == os::identity_of(tree.path(node)));
    } else {
      CHECK_FALSE(tree.folder_identity(node));
    }
  }

  for (const fs::path& file : fixture.file_paths) {
    const auto node = query::resolve(tree, file.generic_string());
    REQUIRE(node);
    CHECK(tree.logical(*node) == fs::file_size(file));
    CHECK(tree.allocated(*node) == test::allocated_bytes(file));
  }
  const auto deep = query::resolve(tree, (fixture.root() / "b/bb").generic_string());
  REQUIRE(deep);
  CHECK(tree.allocated(*deep) == test::allocated_bytes(fixture.root() / "b/bb") +
                                     test::allocated_bytes(fixture.root() / "b/bb/bbb") +
                                     test::allocated_bytes(fixture.root() / "b/bb/bbb/deep.bin"));
}

TEST_CASE("a hard link counts one time in the tree") {
  const test::TempDir dir;
  test::write_file(dir.path() / "x" / "data", 1 << 20);
  fs::create_directories(dir.path() / "y");
  fs::create_hard_link(dir.path() / "x" / "data", dir.path() / "y" / "same");
  auto result = scan(dir.path(), ScanOptions{.file_mode = true});
  REQUIRE(result);
  const Totals totals = result->root().total;
  const tree::Tree tree = tree_from_scan(std::move(*result));
  CHECK(tree.allocated(tree::kRoot) == totals.allocated);
  CHECK(tree.files(tree::kRoot) == 2);
  CHECK(tree.logical(tree::kRoot) == (1 << 20));
  CHECK(tree.allocated(tree::kRoot) < 2 * (1 << 20));
  const auto owner = test::find_child(tree, test::find_child(tree, tree::kRoot, "x"), "data");
  const auto alias = test::find_child(tree, test::find_child(tree, tree::kRoot, "y"), "same");
  CHECK(tree.logical(owner) == (1 << 20));
  CHECK(tree.logical(alias) == 0);
  CHECK(tree.allocated(alias) == 0);
  REQUIRE(tree.hard_link(owner));
  REQUIRE(tree.hard_link(alias));
  CHECK(tree.hard_link(owner)->file_id == tree.hard_link(alias)->file_id);
  CHECK(tree.hard_link(owner)->dev == tree.hard_link(alias)->dev);
  CHECK(tree.hard_link(alias)->logical == (1 << 20));
}

TEST_CASE("the tree has the times of the scan, and a directory the time of its newest file",
          "[macos]") {
  const test::TempDir dir;
  test::write_file(dir.path() / "a" / "f", 10);
  test::write_file(dir.path() / "a" / "b" / "g", 10);
  fs::create_directories(dir.path() / "e" / "empty");
  test::set_modified_time(dir.path() / "a" / "f", 1'000'000'000);
  test::set_modified_time(dir.path() / "a" / "b" / "g", 1'300'000'000);
  test::set_modified_time(dir.path() / "a" / "b", 1'050'000'000);
  test::set_modified_time(dir.path() / "a", 1'500'000'000);
  test::set_modified_time(dir.path() / "e" / "empty", 1'600'000'000);
  test::set_modified_time(dir.path() / "e", 1'700'000'000);
  test::set_modified_time(dir.path(), 1'010'000'000);
  auto result = scan(dir.path(), ScanOptions{.file_mode = true});
  REQUIRE(result);
  const tree::Tree tree = tree_from_scan(std::move(*result));

  const auto node = [&](const char* path) {
    const auto found = query::resolve(tree, (dir.path() / path).generic_string());
    REQUIRE(found);
    return *found;
  };
  CHECK(tree.modified(node("a/f")) == 1'000'000'000U);
  CHECK(tree.created(node("a/f")) == 1'000'000'000U);
  CHECK(tree.modified(node("a/b")) == 1'300'000'000U);
  CHECK(tree.created(node("a/b")) == 1'050'000'000U);
  CHECK(tree.modified(node("a")) == 1'300'000'000U);
  CHECK(tree.created(node("a")) == 1'500'000'000U);
  CHECK(tree.modified(node("e")) == 1'700'000'000U);
  CHECK(tree.modified(node("e/empty")) == 1'600'000'000U);
  CHECK(tree.modified(tree::kRoot) == 1'300'000'000U);
  CHECK(tree.created(tree::kRoot) == 1'010'000'000U);
}

TEST_CASE("every scan of an unchanged folder gives the same map") {
  const test::TempDir dir;
  for (int i = 0; i < 30; ++i) {
    for (int j = 0; j < 10; ++j) {
      test::write_file(dir.path() / std::format("d{:02}/s{}/f{}", i, j % 3, j), 4096);
    }
    test::write_text(dir.path() / std::format("d{:02}/empty", i), "");
  }
  for (int k = 0; k < 4; ++k) {
    const fs::path file = dir.path() / std::format("d29/big{}", k);
    test::write_file(file, (k + 1) * 64 * 1024);
    for (int i = k; i < 29; i += 4) {
      fs::create_hard_link(file, dir.path() / std::format("d{:02}/s0/l{}", i, k));
    }
  }
  const auto map_of_scan = [&] {
    auto result = scan(dir.path(), ScanOptions{.threads = 8, .file_mode = true});
    REQUIRE(result);
    const tree::Tree tree = tree_from_scan(std::move(*result));
    std::vector<std::pair<std::string, treemap::Rect>> rects;
    const auto map = query::treemap(tree, tree::kRoot, {.width = 900, .height = 600, .min_px = 1});
    for (const query::MapRect& rect : map.rects) {
      rects.emplace_back(rect.node == tree::kNoNode ? "" : tree.path(rect.node), rect.box);
    }
    return rects;
  };
  const auto first = map_of_scan();
  for (int run = 0; run < 10; ++run) CHECK(map_of_scan() == first);
}

TEST_CASE("a directory-mode scan is refused") {
  const test::TempDir dir;
  auto result = scan(dir.path(), ScanOptions{});
  REQUIRE(result);
  CHECK_THROWS_AS(tree_from_scan(std::move(*result)), std::invalid_argument);
}

TEST_CASE("a file dated in the future keeps its time but not its folder's") {
  const test::TempDir dir;
  test::write_file(dir.path() / "a" / "old", 10);
  test::write_file(dir.path() / "a" / "future", 10);
  test::write_file(dir.path() / "a" / "soon", 10);
  const std::int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
  test::set_modified_time(dir.path() / "a" / "old", 1'000'000'000);
  test::set_modified_time(dir.path() / "a" / "future", now + 10 * 365 * 86'400);
  test::set_modified_time(dir.path() / "a" / "soon", now + 3600);
  test::write_file(dir.path() / "b" / "future", 10);
  test::set_modified_time(dir.path() / "b" / "future", now + 2 * 86'400);
  test::set_modified_time(dir.path() / "b", 1'100'000'000);
  ScanProgress progress;
  auto outcome = disk_scanner(2)(dir.path().generic_string(), progress, {});
  REQUIRE(outcome);
  const tree::Tree& tree = outcome->tree;

  const auto node = [&](const char* path) {
    const auto found = query::resolve(tree, (dir.path() / path).generic_string());
    REQUIRE(found);
    return *found;
  };
  CHECK(tree.modified(node("a/future")) == static_cast<UnixTime>(now + 10 * 365 * 86'400));
  CHECK(tree.modified(node("a")) == static_cast<UnixTime>(now + 3600));
  CHECK(tree.modified(node("b")) == 1'100'000'000U);
  CHECK(tree.modified(node("b/future")) == static_cast<UnixTime>(now + 2 * 86'400));
  CHECK(tree.modified(tree::kRoot) == static_cast<UnixTime>(now + 3600));
}

TEST_CASE("nodes_of finds the nodes of paths and leaves out the rest") {
  const tree::Tree tree = test::sample_tree();
  const std::vector<std::string> paths{"/r/b", "/r/no-such", "/r/a/empty", "/r"};
  const std::vector<tree::NodeRef> nodes = nodes_of(tree, paths);
  REQUIRE(nodes.size() == 3);
  CHECK(std::ranges::is_sorted(nodes));
  CHECK(tree.path(nodes[0]) == "/r");
}

TEST_CASE("a mount point that was not entered is an empty folder of the tree, marked", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir work;
  const fs::path tree_root = fs::canonical(work.path()) / "tree";
  const fs::path mnt = tree_root / "mnt";
  fs::create_directories(mnt);
  test::write_file(tree_root / "own.bin", 5);
  const auto attached = test::MountedImage::attach(work.path() / "img.dmg", mnt);
  if (!attached) SKIP("hdiutil could not create or attach a disk image");
  const test::MountedImage mounted(*attached);
  test::write_file(mnt / "inside.bin", 4000);

  ScanProgress progress;
  auto plain = disk_scanner(2)(tree_root.generic_string(), progress, {});
  REQUIRE(plain);
  REQUIRE(plain->not_entered.size() == 1);
  const tree::NodeRef node = plain->not_entered[0];
  CHECK(plain->tree.path(node) == mnt.generic_string());
  CHECK(plain->tree.is_dir(node));
  CHECK(plain->tree.allocated(node) == 0);
  CHECK(plain->tree.child_count(node) == 0);
  CHECK(plain->tree.files(tree::kRoot) == 1);

  auto crossed = disk_scanner(2, {"mnt"})(tree_root.generic_string(), progress, {});
  REQUIRE(crossed);
  CHECK(crossed->not_entered.empty());
  CHECK(crossed->tree.files(tree::kRoot) == 2);
  const auto inside = query::resolve(crossed->tree, (mnt / "inside.bin").generic_string());
  REQUIRE(inside);
  CHECK(crossed->tree.logical(*inside) == 4000);
  REQUIRE(crossed->crossed_mounts.size() == 1);
  CHECK(crossed->crossed_mounts.front().path == mnt.generic_string());

  Service service(tree_root.generic_string(), disk_scanner(2), nullptr);
  service.start_initial_scan();
  service.wait_until_idle();
  const auto before = service.ready();
  REQUIRE(before);
  REQUIRE(before->not_entered.size() == 1);
  test::write_file(tree_root / "own.bin", 12);
  REQUIRE(service.start_mount(before->id, before->not_entered.front()) == api::MountStart::started);
  service.wait_until_idle();
  const auto after = service.ready();
  INFO(service.status().error.value_or(""));
  REQUIRE(after->id != before->id);
  CHECK(after->stats.logical == 4005);
  CHECK(after->not_entered.empty());
  REQUIRE(after->crossed_mounts.size() == 1);
  CHECK(after->crossed_mounts.front().path == mnt.generic_string());
  CHECK(after->crossed_mounts.front().allocated == crossed->crossed_mounts.front().allocated);
}

}  // namespace
}  // namespace maior::server
