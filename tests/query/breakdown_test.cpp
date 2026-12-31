#include "query/breakdown.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <vector>

#include "support/sample_tree.h"
#include "support/synthetic_tree.h"
#include "tree/builder.h"

namespace maior::query {
namespace {

using tree::kRoot;
using tree::NodeRef;

constexpr UnixTime kScanEnd = 1'800'000'000;
constexpr UnixTime kDay = kSecondsPerDay;

int group_named(std::string_view name) {
  for (const Group& group : groups()) {
    if (group.name == name) return group.id;
  }
  return -100;
}

// /t/{a.jpg 100, src/{m.cpp 10, n.cpp 20, deep/p.png 5}, bin/tool 1000}
tree::Tree typed_tree() {
  tree::TreeBuilder builder("/t");
  builder.add_file(kRoot, "a.jpg", 100, 90);
  const NodeRef src = builder.add_dir(kRoot, "src");
  builder.add_file(src, "m.cpp", 10, 9);
  builder.add_file(src, "n.cpp", 20, 19);
  builder.add_file(builder.add_dir(src, "deep"), "p.png", 5, 4);
  builder.add_file(builder.add_dir(kRoot, "bin"), "tool", 1000, 999);
  return std::move(builder).build();
}

TEST_CASE("file groups give a group to each file and none to directories") {
  const tree::Tree tree = typed_tree();
  const auto groups = file_groups(tree);
  REQUIRE(groups.size() == tree.size());
  CHECK(groups[0] == kNoGroup);
  const NodeRef bin = test::find_child(tree, kRoot, "bin");
  CHECK(groups[bin.value()] == kNoGroup);
  CHECK(groups[test::find_child(tree, bin, "tool").value()] ==
        group_named("applications and binaries"));
  CHECK(groups[test::find_child(tree, kRoot, "a.jpg").value()] == group_named("images"));
}

TEST_CASE("a breakdown sums the files of a subtree by group") {
  const tree::Tree tree = typed_tree();
  const auto groups = file_groups(tree);
  const auto all = breakdown(tree, kRoot, groups, kScanEnd).groups;
  const auto images = static_cast<std::size_t>(group_named("images"));
  const auto source = static_cast<std::size_t>(group_named("source code"));
  const auto apps = static_cast<std::size_t>(group_named("applications and binaries"));
  CHECK(all[images].allocated == 105);
  CHECK(all[images].logical == 94);
  CHECK(all[images].files == 2);
  CHECK(all[source].allocated == 30);
  CHECK(all[source].files == 2);
  CHECK(all[apps].files == 1);
  std::uint64_t files = 0;
  for (const GroupTotals& totals : all) files += totals.files;
  CHECK(files == tree.files(kRoot));

  const NodeRef src = test::find_child(tree, kRoot, "src");
  const auto part = breakdown(tree, src, groups, kScanEnd).groups;
  CHECK(part[images].allocated == 5);
  CHECK(part[source].allocated == 30);
  CHECK(part[apps].files == 0);

  const auto file =
      breakdown(tree, test::find_child(tree, kRoot, "a.jpg"), groups, kScanEnd).groups;
  CHECK(file[images].files == 1);
}

TEST_CASE("a breakdown of every directory of a random tree matches its totals") {
  const tree::Tree tree = test::random_tree(9, 5000);
  const auto groups = file_groups(tree);
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const NodeRef node(i);
    if (!tree.is_dir(node)) continue;
    GroupTotals sum;
    const auto result = breakdown(tree, node, groups, kScanEnd);
    for (const GroupTotals& totals : result.groups) {
      sum.allocated += totals.allocated;
      sum.logical += totals.logical;
      sum.files += totals.files;
    }
    CHECK(sum.files == tree.files(node));
    CHECK(sum.logical == tree.logical(node));
    CHECK(sum.allocated <= tree.allocated(node));  // the directories' own sizes are not files
  }
}

TEST_CASE("an age breakdown puts files and a directory's own size in their class") {
  tree::TreeBuilder builder("/t", 7);
  builder.set_times(kRoot, {.modified = kScanEnd - 5000 * kDay});
  builder.add_file(kRoot, "new", 100, 90, {.modified = kScanEnd - kDay});
  const NodeRef old = builder.add_dir(kRoot, "old", 4096, {.modified = kScanEnd});
  builder.add_file(old, "a", 1000, 999, {.modified = kScanEnd - 2000 * kDay});
  builder.add_file(old, "b", 10, 9, {.modified = kScanEnd - 1095 * kDay});
  builder.add_file(kRoot, "unknown", 5, 4);
  const tree::Tree tree = std::move(builder).build();

  const auto groups = file_groups(tree);
  const auto all = breakdown(tree, kRoot, groups, kScanEnd).ages;
  // The root's newest file is "new", so its own 7 bytes are fresh.
  CHECK(all[0].allocated == 107);
  CHECK(all[0].logical == 90);
  CHECK(all[0].files == 1);
  CHECK(all[5].allocated == 1010 + 4096);
  CHECK(all[5].logical == 1008);
  CHECK(all[5].files == 2);
  CHECK(all[kAgeClassCount].allocated == 5);
  CHECK(all[kAgeClassCount].files == 1);
  for (std::size_t slot = 1; slot < 5; ++slot) CHECK(all[slot].allocated == 0);

  const auto file = breakdown(tree, test::find_child(tree, kRoot, "new"), groups, kScanEnd).ages;
  CHECK(file[0].allocated == 100);
  CHECK(file[0].files == 1);
}

TEST_CASE("a breakdown outside the tree has no totals") {
  const auto empty = [](const GroupTotals& totals) {
    return totals.allocated == 0 && totals.logical == 0 && totals.files == 0;
  };
  const auto tree = typed_tree();
  for (const auto& result :
       {breakdown({}, kRoot, {}, kScanEnd), breakdown(tree, NodeRef(999), {}, kScanEnd),
        breakdown(tree, tree::kNoNode, {}, kScanEnd)}) {
    CHECK(std::ranges::all_of(result.groups, empty));
    CHECK(std::ranges::all_of(result.ages, empty));
  }
}

TEST_CASE("a breakdown keeps 64-bit totals and counts zero-byte files") {
  tree::TreeBuilder builder("/t", 7);
  builder.add_file(kRoot, "huge.jpg", UINT64_MAX, UINT64_MAX, {.modified = kScanEnd});
  builder.add_file(kRoot, "empty.jpg", 0, 0);
  const auto tree = std::move(builder).build();
  const auto result = breakdown(tree, kRoot, file_groups(tree), kScanEnd);
  const auto& images = result.groups[static_cast<std::size_t>(group_named("images"))];
  CHECK(images.allocated == UINT64_MAX);
  CHECK(images.logical == UINT64_MAX);
  CHECK(images.files == 2);
  CHECK(result.ages[0].allocated == UINT64_MAX);
  CHECK(result.ages[0].logical == UINT64_MAX);
  CHECK(result.ages[0].files == 1);
  CHECK(result.ages[kAgeClassCount].files == 1);
}

TEST_CASE("the age classes of a directory sum to its size") {
  const auto seed = GENERATE(1U, 2U, 3U);
  const tree::Tree tree =
      test::synthetic_tree({.seed = seed, .nodes = 3000, .root = "/random", .now = kScanEnd});
  const auto groups = file_groups(tree);
  std::uint32_t dirs = 0;
  for (std::uint32_t id = 0; id < tree.size(); ++id) {
    const NodeRef node(id);
    if (!tree.is_dir(node)) continue;
    ++dirs;
    const auto ages = breakdown(tree, node, groups, kScanEnd).ages;
    std::uint64_t allocated = 0;
    std::uint64_t logical = 0;
    std::uint64_t files = 0;
    for (const GroupTotals& totals : ages) {
      allocated += totals.allocated;
      logical += totals.logical;
      files += totals.files;
    }
    CHECK(allocated == tree.allocated(node));
    CHECK(logical == tree.logical(node));
    CHECK(files == tree.files(node));
  }
  CHECK(dirs > 100);
}

}  // namespace
}  // namespace maior::query
