#include "tree/tree.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "support/counting_memory.h"
#include "support/sample_tree.h"
#include "support/synthetic_tree.h"
#include "tree/builder.h"

namespace maior::tree {
namespace {

using test::find_child;

std::vector<std::string> child_names(const Tree& tree, NodeRef id) {
  std::vector<std::string> names;
  for (const NodeRef child : tree.children(id)) names.emplace_back(tree.name(child));
  return names;
}

// Sizes 16, links and counts 16, the name offset 4, times 8, kind 1: no padding.
constexpr std::size_t kNodeBytes = 45;

TEST_CASE("the builder takes all memory from its resource, and the tree keeps two blocks") {
  test::CountingMemory memory;
  {
    TreeBuilder builder("/m", 0, &memory);
    const NodeRef dir = builder.add_dir(kRoot, "dir");
    for (int i = 0; i < 1000; ++i) builder.add_file(dir, "f" + std::to_string(i), 4096, 10);
    CHECK(memory.blocks() > 0);
    const Tree tree = std::move(builder).build();
    // The debug runtime of MSVC takes one more small block for each container.
#if !defined(_MSC_VER) || _ITERATOR_DEBUG_LEVEL == 0
    CHECK(memory.blocks() == 2);
    CHECK(memory.bytes() == tree.memory_bytes());
#endif
    CHECK(tree.memory_bytes() ==
          1002 * kNodeBytes + std::string_view("/m dir ").size() + 10 * 3 + 90 * 4 + 900 * 5);
    CHECK(tree.allocated(kRoot) == 4096 * 1000);
  }
  CHECK(memory.blocks() == 0);
}

TEST_CASE("a node of a built tree takes 45 bytes and its name") {
  test::CountingMemory memory;
  std::pmr::memory_resource* const before = std::pmr::set_default_resource(&memory);
  const Tree tree = test::synthetic_tree({.seed = 7, .nodes = 20'000, .now = 1'800'000'000});
  std::pmr::set_default_resource(before);
  REQUIRE(tree.size() == 20'000);
  std::size_t name_bytes = 0;
  for (std::uint32_t i = 0; i < tree.size(); ++i) name_bytes += tree.name(NodeRef(i)).size() + 1;
  CHECK(memory.bytes() == tree.memory_bytes());
  CHECK(memory.bytes() - name_bytes == tree.size() * kNodeBytes);
}

TEST_CASE("hard link facts survive sorting and pruning without charging unrelated cuts") {
  test::CountingMemory memory;
  TreeBuilder builder("/test", 0, &memory);
  const auto left = builder.add_dir(kRoot, "left");
  const auto right = builder.add_dir(kRoot, "right");
  const auto nested = builder.add_dir(right, "nested");
  const auto owner = builder.add_file(left, "data", 8192, 5000);
  const auto alias = builder.add_file(nested, "alias", 0, 0);
  builder.add_file(right, "ordinary", 16384, 15000);
  builder.record_hard_link(owner, {5, 88}, 5000);
  builder.record_hard_link(alias, {5, 88}, 5000);
  const auto tree = std::move(builder).build();
#if !defined(_MSC_VER) || _ITERATOR_DEBUG_LEVEL == 0
  CHECK(memory.bytes() == tree.memory_bytes());
#endif
  const auto r = find_child(tree, kRoot, "right");
  const auto kept = find_child(tree, r, "nested");
  const auto link = find_child(tree, kept, "alias");
  REQUIRE(tree.hard_link(link));
  CHECK(tree.hard_link(link)->logical == 5000);
  CHECK(tree.logical(link) == 0);
  CHECK_FALSE(tree.hard_link(r));
  CHECK_FALSE(tree.hard_link(find_child(tree, r, "ordinary")));
  CHECK(removed_by(tree, {.node = r}).hard_links);
  const Cut cut{.node = r, .kept = {kept}};
  CHECK_FALSE(removed_by(tree, cut).hard_links);
  const auto pruned = without_parts(tree, std::span(&cut, 1));
  CHECK_FALSE(pruned.split_hard_links);
  const auto& next = pruned.tree;
  const auto folder = find_child(next, find_child(next, kRoot, "right"), "nested");
  const auto after = find_child(next, folder, "alias");
  REQUIRE(next.hard_link(after));
  CHECK(next.hard_link(after)->file_id == 88);
  CHECK(next.hard_link(after)->dev == 5);
  CHECK(without_subtree(next, find_child(next, kRoot, "left")).split_hard_links);
}

TEST_CASE("a pruned tree gives the bytes to the first surviving link before sorting") {
  TreeBuilder builder("/test");
  const auto removed = builder.add_dir(kRoot, "0");
  const auto survivor = builder.add_dir(kRoot, "a");
  builder.record_hard_link(builder.add_file(removed, "data", 8192, 5000), {5, 88}, 5000);
  builder.record_hard_link(builder.add_file(removed, "other", 0, 0), {5, 88}, 5000);
  builder.record_hard_link(builder.add_file(kRoot, "a.bin", 0, 0), {5, 88}, 5000);
  builder.record_hard_link(builder.add_file(survivor, "z", 0, 0), {5, 88}, 5000);
  builder.add_file(survivor, "tiny", 512, 10);
  builder.add_file(kRoot, "large", 4096, 3000);
  const auto tree = std::move(builder).build();
  const auto pruned = without_subtree(tree, find_child(tree, kRoot, "0"));
  const auto& next = pruned.tree;
  REQUIRE(pruned.split_hard_links);
  CHECK(child_names(next, kRoot) == std::vector<std::string>{"a", "large", "a.bin"});
  const auto dir = find_child(next, kRoot, "a");
  CHECK(child_names(next, dir) == std::vector<std::string>{"z", "tiny"});
  CHECK(next.allocated(find_child(next, dir, "z")) == 8192);
  CHECK(next.logical(find_child(next, dir, "z")) == 5000);
  CHECK(next.allocated(find_child(next, kRoot, "a.bin")) == 0);
  CHECK(next.allocated(dir) == 8704);
  CHECK(next.logical(dir) == 5010);
  CHECK(next.files(dir) == 2);
  CHECK(next.allocated(kRoot) == tree.allocated(kRoot));
  CHECK(next.logical(kRoot) == tree.logical(kRoot));
  CHECK(next.files(kRoot) == 4);
  CHECK(next.dirs(kRoot) == 1);
  for (std::uint32_t i = 0; i < next.size(); ++i)
    CHECK(next.path(NodeRef(i)) == tree.path(NodeRef(pruned.old_of_new[i])));
  const auto last = without_subtree(next, dir);
  CHECK(last.tree.logical(find_child(last.tree, kRoot, "a.bin")) == 5000);
  CHECK(last.tree.allocated(kRoot) == 8192 + 4096);
}

TEST_CASE("two hard link groups promote their surviving names in different folders") {
  TreeBuilder builder("/test");
  const auto old = builder.add_dir(kRoot, "a");
  const auto b = builder.add_dir(kRoot, "b");
  const auto c = builder.add_dir(kRoot, "c");
  builder.record_hard_link(builder.add_file(old, "one", 8192, 6000), {3, 10}, 6000);
  builder.record_hard_link(builder.add_file(old, "two", 4096, 3000), {3, 11}, 3000);
  builder.record_hard_link(builder.add_file(c, "second", 0, 0), {3, 11}, 3000);
  builder.record_hard_link(builder.add_file(b, "first", 0, 0), {3, 10}, 6000);
  builder.add_file(kRoot, "ordinary", 5000, 4200);
  builder.add_file(b, "small", 512, 10);
  builder.add_file(c, "medium", 2048, 1024);
  const auto tree = std::move(builder).build();
  const auto pruned = without_subtree(tree, find_child(tree, kRoot, "a"));
  const auto& next = pruned.tree;
  REQUIRE(pruned.split_hard_links);
  CHECK(child_names(next, kRoot) == std::vector<std::string>{"b", "c", "ordinary"});
  const auto left = find_child(next, kRoot, "b");
  const auto right = find_child(next, kRoot, "c");
  CHECK(child_names(next, left) == std::vector<std::string>{"first", "small"});
  CHECK(child_names(next, right) == std::vector<std::string>{"second", "medium"});
  CHECK(next.allocated(left) == 8704);
  CHECK(next.allocated(right) == 6144);
  CHECK(next.logical(left) == 6010);
  CHECK(next.logical(right) == 4024);
  CHECK(next.allocated(kRoot) == tree.allocated(kRoot));
  CHECK(next.logical(kRoot) == tree.logical(kRoot));
}

TEST_CASE("a kept hard link gains only the sizes of its own removed name") {
  TreeBuilder builder("/test");
  const auto dir = builder.add_dir(kRoot, "set");
  const auto keep = builder.add_dir(dir, "keep");
  builder.record_hard_link(builder.add_file(dir, "a", 0, 9000), {3, 10}, 9000);
  builder.record_hard_link(builder.add_file(dir, "b", 4096, 0), {3, 11}, 0);
  builder.record_hard_link(builder.add_file(keep, "a", 0, 0), {3, 10}, 9000);
  builder.record_hard_link(builder.add_file(keep, "b", 0, 0), {3, 11}, 0);
  builder.add_file(dir, "unrelated", 1024, 17);
  const auto tree = std::move(builder).build();
  const auto top = find_child(tree, kRoot, "set");
  const Cut cut{.node = top, .kept = {find_child(tree, top, "keep")}};
  const auto pruned = without_parts(tree, std::span(&cut, 1));
  const auto& next = pruned.tree;
  const auto folder = find_child(next, find_child(next, kRoot, "set"), "keep");
  REQUIRE(pruned.split_hard_links);
  CHECK(next.logical(find_child(next, folder, "a")) == 9000);
  CHECK(next.allocated(find_child(next, folder, "b")) == 4096);
  CHECK(next.logical(kRoot) == 9000);
  CHECK(next.allocated(kRoot) == 4096);
  CHECK(next.files(kRoot) == 2);
}

TEST_CASE("whole hard-link groups leave no stale folder markers after repeated cuts") {
  TreeBuilder builder("/test");
  const auto cache = builder.add_dir(kRoot, "cache");
  const auto layer = builder.add_dir(cache, "layer");
  const auto nested = builder.add_dir(layer, "nested");
  const auto other = builder.add_dir(kRoot, "other");
  builder.add_file(cache, "regular", 512, 10);
  const auto group = [&](NodeRef parent, os::FileIdentity identity) {
    builder.record_hard_link(builder.add_file(parent, "a", 8192, 5000), identity, 5000);
    builder.record_hard_link(builder.add_file(parent, "b", 0, 0), identity, 5000);
  };
  group(nested, {3, 88});
  SECTION("the same file number on another volume") { group(other, {5, 88}); }
  SECTION("the same low bits on this volume") { group(other, {3, (1ULL << 48) | 88}); }
  const auto tree = std::move(builder).build();
  const auto old_cache = find_child(tree, kRoot, "cache");
  const auto old_layer = find_child(tree, old_cache, "layer");
  const auto first = without_subtree(tree, find_child(tree, old_layer, "nested"));
  CHECK_FALSE(first.split_hard_links);
  CHECK(tree.has_hard_links(old_cache));
  CHECK(first.tree.logical(kRoot) == 5010);
  const auto new_cache = find_child(first.tree, kRoot, "cache");
  CHECK_FALSE(first.tree.has_hard_links(new_cache));
  CHECK_FALSE(first.tree.has_hard_links(find_child(first.tree, new_cache, "layer")));
  CHECK_FALSE(removed_by(first.tree, {.node = new_cache}).hard_links);
  CHECK(first.tree.has_hard_links(kRoot));
  const auto folder = find_child(first.tree, kRoot, "other");
  const auto second = without_subtree(first.tree, find_child(first.tree, folder, "b"));
  CHECK(second.split_hard_links);
  const auto remaining = find_child(second.tree, kRoot, "other");
  REQUIRE(second.tree.hard_link(find_child(second.tree, remaining, "a")));
  const auto last = without_subtree(second.tree, remaining);
  CHECK_FALSE(last.split_hard_links);
  CHECK_FALSE(last.tree.has_hard_links(kRoot));
  CHECK(last.tree.logical(kRoot) == 10);
  CHECK(last.tree.allocated(kRoot) == 512);
}

TEST_CASE("the scan identity index uses 16 bytes per folder including the root and none per file") {
  test::CountingMemory memory;
  constexpr std::size_t directories = 1024;
  constexpr std::size_t files = 8192;
  const auto build = [&](bool record) {
    TreeBuilder builder("/test", 0, &memory);
    builder.reserve(directories + files, 0, record ? directories : 0);
    if (record) builder.record_folder(kRoot, {23, 1});
    for (std::size_t i = 1; i < directories; ++i) {
      const auto child = builder.add_dir(kRoot, "dir" + std::to_string(i));
      if (record) builder.record_folder(child, {23, i + 1});
    }
    for (std::size_t i = 0; i < files; ++i) builder.add_file(kRoot, std::to_string(i), 4096, 40);
    return std::move(builder).build();
  };
  const auto base = build(false);
  const auto live = build(true);
  CHECK(live.memory_bytes() - base.memory_bytes() == directories * 16);
#if !defined(_MSC_VER) || _ITERATOR_DEBUG_LEVEL == 0
  CHECK(memory.bytes() == live.memory_bytes() + base.memory_bytes());
#endif
  CHECK_FALSE(base.folder_identity(kRoot));
  CHECK(live.folder_identity(kRoot) == os::FileIdentity{23, 1});
  CHECK(live.folder_identity(find_child(live, kRoot, "dir17")) == os::FileIdentity{23, 18});
  CHECK_FALSE(live.folder_identity(find_child(live, kRoot, "17")));
}

TEST_CASE("totals cover the whole subtree") {
  const Tree tree = test::sample_tree();
  REQUIRE(tree.size() == 8);
  CHECK(tree.name(kRoot) == "/r");
  CHECK(tree.is_dir(kRoot));
  CHECK(tree.allocated(kRoot) == 1450);
  CHECK(tree.logical(kRoot) == 391);
  CHECK(tree.files(kRoot) == 4);
  CHECK(tree.dirs(kRoot) == 3);

  const NodeRef a = find_child(tree, kRoot, "a");
  CHECK(tree.allocated(a) == 400);
  CHECK(tree.files(a) == 2);
  CHECK(tree.dirs(a) == 1);
  const NodeRef x = find_child(tree, a, "x");
  CHECK(tree.kind(x) == NodeKind::file);
  CHECK(tree.files(x) == 1);
  CHECK(tree.dirs(x) == 0);
  CHECK(tree.child_count(x) == 0);
}

TEST_CASE("totals of sizes that a file system can report stop at the largest value") {
  constexpr std::uint64_t kHalf = std::uint64_t{1} << 63;
  TreeBuilder builder("/r");
  const NodeRef dir = builder.add_dir(kRoot, "d", 4096);
  builder.add_file(dir, "big", kHalf, kHalf);
  builder.add_file(dir, "bigger", kHalf + 5, kHalf + 5);
  builder.add_file(kRoot, "small", 10, 10);
  const Tree tree = std::move(builder).build();
  const NodeRef d = find_child(tree, kRoot, "d");
  CHECK(tree.allocated(d) == std::numeric_limits<std::uint64_t>::max());
  CHECK(tree.logical(d) == std::numeric_limits<std::uint64_t>::max());
  CHECK(tree.allocated(kRoot) == std::numeric_limits<std::uint64_t>::max());
  CHECK(tree.files(kRoot) == 3);
}

TEST_CASE("the levels of a subtree are runs of node ids") {
  const Tree tree = test::random_tree(4, 3000);
  for (std::uint32_t i = 0; i < tree.size(); i += 37) {
    const NodeRef top(i);
    std::uint64_t files = 0;
    std::size_t nodes = 0;
    for (ChildRange level(i, i + 1); !level.empty(); level = tree.next_level(level)) {
      for (const NodeRef node : level) {
        ++nodes;
        if (!tree.is_dir(node)) ++files;
        NodeRef up = node;
        while (up != top && up != kNoNode) up = tree.parent(up);
        CHECK(up == top);
      }
    }
    CHECK(files == tree.files(top));
    CHECK(nodes == 1 + tree.files(top) + tree.dirs(top) - (tree.is_dir(top) ? 0 : 1));
  }
}

TEST_CASE("children are sorted by allocated size, ties by name") {
  const Tree tree = test::sample_tree();
  CHECK(child_names(tree, kRoot) == std::vector<std::string>{"b", "a", "z"});
  const NodeRef a = find_child(tree, kRoot, "a");
  CHECK(child_names(tree, a) == std::vector<std::string>{"y", "x", "empty"});

  TreeBuilder builder("/t");
  builder.add_file(kRoot, "b", 5, 5);
  builder.add_file(kRoot, "a", 5, 5);
  const Tree ties = std::move(builder).build();
  CHECK(child_names(ties, kRoot) == std::vector<std::string>{"a", "b"});
}

TEST_CASE("parents, ancestors and paths") {
  const Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const NodeRef empty = find_child(tree, a, "empty");
  CHECK(tree.parent(kRoot) == kNoNode);
  CHECK(tree.parent(a) == kRoot);
  CHECK(tree.parent(empty) == a);
  CHECK(tree.ancestors(empty) == std::vector<NodeRef>{kRoot, a});
  CHECK(tree.ancestors(kRoot).empty());
  CHECK(tree.path(kRoot) == "/r");
  CHECK(tree.path(empty) == "/r/a/empty");
}

TEST_CASE("a root of / gives no double slash") {
  TreeBuilder builder("/");
  builder.add_file(kRoot, "etc", 1, 1);
  const Tree tree = std::move(builder).build();
  CHECK(tree.path(NodeRef(1)) == "/etc");
}

TEST_CASE("the structure holds on random trees") {
  const auto seed = GENERATE(1U, 2U, 3U, 4U, 5U);
  const Tree tree = test::random_tree(seed, 3000);
  REQUIRE(tree.size() == 3000);
  std::vector<int> seen(tree.size(), 0);
  seen[0] = 1;
  for (std::uint32_t index = 0; index < tree.size(); ++index) {
    const NodeRef id(index);
    std::uint64_t allocated = 0;
    std::uint64_t files = 0;
    std::uint64_t dirs = 0;
    std::uint64_t previous = UINT64_MAX;
    for (const NodeRef child : tree.children(id)) {
      REQUIRE(tree.is_dir(id));
      CHECK(tree.parent(child) == id);
      CHECK(tree.path(child) == tree.path(id) + "/" + std::string(tree.name(child)));
      CHECK(tree.allocated(child) <= previous);
      previous = tree.allocated(child);
      allocated += tree.allocated(child);
      files += tree.files(child);
      dirs += tree.dirs(child) + (tree.is_dir(child) ? 1 : 0);
      ++seen[child.value()];
    }
    if (tree.is_dir(id)) {
      CHECK(tree.allocated(id) == allocated + (id == kRoot ? 0 : 4096));
      CHECK(tree.files(id) == files);
      CHECK(tree.dirs(id) == dirs);
    }
  }
  CHECK(std::ranges::all_of(seen, [](int count) { return count == 1; }));
}

TEST_CASE("the builder rejects a file as a parent") {
  TreeBuilder builder("/t");
  const NodeRef file = builder.add_file(kRoot, "f", 1, 1);
  CHECK_THROWS_AS(builder.add_file(file, "g", 1, 1), std::invalid_argument);
  CHECK_THROWS_AS(builder.add_file(NodeRef(99), "g", 1, 1), std::invalid_argument);
}

TEST_CASE("a directory's modified time is the newest file time in its subtree") {
  TreeBuilder builder("/t");
  const NodeRef a = builder.add_dir(kRoot, "a", 0, {.created = 5, .modified = 500});
  const NodeRef b = builder.add_dir(a, "b", 0, {.created = 6, .modified = 50});
  builder.add_file(b, "g", 1, 1, {.created = 7, .modified = 300});
  builder.add_file(a, "f", 1, 1, {.created = 8, .modified = 100});
  const NodeRef e = builder.add_dir(kRoot, "e", 0, {.created = 9, .modified = 700});
  builder.add_dir(e, "empty", 0, {.created = 10, .modified = 800});
  const Tree tree = std::move(builder).build();

  const NodeRef ta = find_child(tree, kRoot, "a");
  const NodeRef tb = find_child(tree, ta, "b");
  CHECK(tree.modified(ta) == 300U);
  CHECK(tree.modified(tb) == 300U);
  CHECK(tree.created(ta) == 5U);
  CHECK(tree.created(tb) == 6U);
  CHECK(tree.modified(find_child(tree, ta, "f")) == 100U);
  CHECK(tree.created(find_child(tree, ta, "f")) == 8U);

  const NodeRef te = find_child(tree, kRoot, "e");
  CHECK(tree.modified(te) == 700U);
  CHECK(tree.modified(find_child(tree, te, "empty")) == 800U);
  CHECK(tree.modified(kRoot) == 300U);
  CHECK_FALSE(tree.created(kRoot));
}

TEST_CASE("a file without a time does not count for its directory") {
  TreeBuilder builder("/t");
  builder.set_times(kRoot, {.created = 1, .modified = 2});
  const NodeRef only_unknown = builder.add_dir(kRoot, "u", 0, {.created = 3, .modified = 40});
  builder.add_file(only_unknown, "x", 1, 1);
  const NodeRef mixed = builder.add_dir(kRoot, "m", 0, {.created = 4, .modified = 900});
  builder.add_file(mixed, "y", 1, 1);
  builder.add_file(mixed, "z", 1, 1, {.created = kNoTime, .modified = 20});
  const NodeRef unknown_dir = builder.add_dir(kRoot, "n");
  builder.add_dir(unknown_dir, "inner", 0, {.created = 5, .modified = 60});
  const Tree tree = std::move(builder).build();

  CHECK(tree.modified(find_child(tree, kRoot, "u")) == 40U);
  CHECK(tree.modified(find_child(tree, kRoot, "m")) == 20U);
  CHECK_FALSE(tree.created(find_child(tree, find_child(tree, kRoot, "m"), "z")));
  const NodeRef n = find_child(tree, kRoot, "n");
  CHECK_FALSE(tree.modified(n));
  CHECK_FALSE(tree.created(n));
  CHECK(tree.modified(kRoot) == 20U);
  CHECK(tree.created(kRoot) == 1U);
}

TEST_CASE("a file time after the limit does not count for its directories") {
  constexpr UnixTime kLimit = 2'000'000'000;
  TreeBuilder builder("/t");
  builder.set_time_limit(kLimit);
  const NodeRef a = builder.add_dir(kRoot, "a", 0, {.created = 1, .modified = 500});
  builder.add_file(a, "f", 1, 1, {.created = 2, .modified = 1000});
  builder.add_file(a, "z", 1, 1, {.created = 3, .modified = kLimit + 1});
  const NodeRef b = builder.add_dir(kRoot, "b", 0, {.created = 4, .modified = 700});
  builder.add_file(b, "late", 1, 1, {.created = 5, .modified = 4'000'000'000});
  const NodeRef c = builder.add_dir(kRoot, "c", 0, {.created = 6, .modified = 800});
  builder.add_file(c, "edge", 1, 1, {.created = 7, .modified = kLimit});
  const Tree tree = std::move(builder).build();

  const NodeRef ta = find_child(tree, kRoot, "a");
  CHECK(tree.modified(ta) == 1000U);
  CHECK(tree.modified(find_child(tree, ta, "z")) == kLimit + 1);
  const NodeRef tb = find_child(tree, kRoot, "b");
  CHECK(tree.modified(tb) == 700U);
  CHECK(tree.modified(find_child(tree, tb, "late")) == 4'000'000'000U);
  CHECK(tree.modified(find_child(tree, kRoot, "c")) == kLimit);
  CHECK(tree.modified(kRoot) == kLimit);
}

TEST_CASE("the times of the sample tree") {
  const Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  CHECK(tree.modified(a) == 300U);
  CHECK(tree.modified(find_child(tree, a, "empty")) == 700U);
  CHECK(tree.modified(find_child(tree, kRoot, "b")) == 80U);
  CHECK_FALSE(tree.modified(find_child(tree, kRoot, "z")));
  CHECK(tree.modified(kRoot) == 300U);
  CHECK(tree.created(kRoot) == 1U);
}

// Brute force over the levels of each subtree against the single pass of the builder.
TEST_CASE("directory times hold on random trees") {
  const auto seed = GENERATE(1U, 2U, 3U);
  const Tree tree = test::synthetic_tree({.seed = seed, .nodes = 2000, .now = 1'800'000'000});
  for (std::uint32_t index = 0; index < tree.size(); ++index) {
    const NodeRef id(index);
    if (!tree.is_dir(id)) continue;
    std::optional<UnixTime> newest;
    for (ChildRange level = tree.children(id); !level.empty(); level = tree.next_level(level)) {
      for (const NodeRef node : level) {
        if (tree.is_dir(node) || !tree.modified(node)) continue;
        newest = std::max(newest.value_or(0), *tree.modified(node));
      }
    }
    INFO(tree.path(id));
    if (newest) {
      CHECK(tree.modified(id) == newest);
    } else {
      // No file time below: the directory keeps its own, which equals its created time here.
      CHECK(tree.modified(id) == tree.created(id));
    }
  }
}

TEST_CASE("a tree with only a root") {
  const Tree tree = TreeBuilder("/only").build();
  REQUIRE(tree.size() == 1);
  CHECK(tree.children(kRoot).empty());
  CHECK(tree.path(kRoot) == "/only");
}

}  // namespace
}  // namespace maior::tree
