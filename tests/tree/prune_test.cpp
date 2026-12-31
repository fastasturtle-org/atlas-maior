#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "support/sample_tree.h"
#include "tree/builder.h"
#include "tree/tree.h"

namespace maior::tree {
namespace {

using test::find_child;

std::uint64_t own_allocated(const Tree& tree, NodeRef node) {
  std::uint64_t own = tree.allocated(node);
  for (const NodeRef child : tree.children(node)) own -= tree.allocated(child);
  return own;
}

// The same tree built again from scratch without the nodes that skip names: the reference.
template <class Skip>
Tree rebuilt_skipping(const Tree& tree, Skip skip) {
  TreeBuilder builder(tree.name(kRoot), own_allocated(tree, kRoot));
  builder.set_times(kRoot, {.created = tree.created(kRoot).value_or(kNoTime),
                            .modified = tree.modified(kRoot).value_or(kNoTime)});
  std::vector<std::pair<NodeRef, NodeRef>> todo{{kRoot, kRoot}};
  while (!todo.empty()) {
    const auto [old, made] = todo.back();
    todo.pop_back();
    for (const NodeRef child : tree.children(old)) {
      if (skip(child)) continue;
      const NodeTimes times{.created = tree.created(child).value_or(kNoTime),
                            .modified = tree.modified(child).value_or(kNoTime)};
      if (tree.is_dir(child)) {
        todo.emplace_back(
            child, builder.add_dir(made, tree.name(child), own_allocated(tree, child), times));
      } else {
        builder.add_file(made, tree.name(child), tree.allocated(child), tree.logical(child), times);
      }
    }
  }
  return std::move(builder).build();
}

Tree rebuilt_without(const Tree& tree, NodeRef skip) {
  return rebuilt_skipping(tree, [&](NodeRef node) { return node == skip; });
}

bool at_or_below(const Tree& tree, NodeRef node, NodeRef top) {
  for (NodeRef up = node; up != kNoNode; up = tree.parent(up)) {
    if (up == top) return true;
  }
  return false;
}

// Removed: inside a cut, and neither inside a kept node nor on the way to one.
Tree rebuilt_without_parts(const Tree& tree, const std::vector<Cut>& cuts) {
  return rebuilt_skipping(tree, [&](NodeRef node) {
    for (const Cut& cut : cuts) {
      if (!at_or_below(tree, node, cut.node)) continue;
      for (const NodeRef kept : cut.kept) {
        if (at_or_below(tree, node, kept) || at_or_below(tree, kept, node)) return false;
      }
      return true;
    }
    return false;
  });
}

void check_same(const Tree& got, const Tree& want) {
  REQUIRE(got.size() == want.size());
  for (std::uint32_t i = 0; i < got.size(); ++i) {
    const NodeRef node(i);
    INFO("node " << i << " " << want.name(node));
    REQUIRE(got.name(node) == want.name(node));
    CHECK(got.kind(node) == want.kind(node));
    CHECK(got.allocated(node) == want.allocated(node));
    CHECK(got.logical(node) == want.logical(node));
    CHECK(got.files(node) == want.files(node));
    CHECK(got.dirs(node) == want.dirs(node));
    CHECK(got.child_count(node) == want.child_count(node));
    CHECK(got.created(node) == want.created(node));
    if (!got.is_dir(node)) CHECK(got.modified(node) == want.modified(node));
  }
}

TEST_CASE("a removed folder leaves its parent and the totals of each ancestor") {
  const Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const Pruned pruned = without_subtree(tree, a);
  const Tree& after = pruned.tree;
  CHECK(after.size() == tree.size() - 4);
  CHECK(pruned.parent == kRoot);
  CHECK(after.allocated(kRoot) == 1050);
  CHECK(after.logical(kRoot) == 51);
  CHECK(after.files(kRoot) == 2);
  CHECK(after.dirs(kRoot) == 1);
  CHECK(find_child(after, kRoot, "a") == kNoNode);
  REQUIRE(after.child_count(kRoot) == 2);
  CHECK(after.name(*after.children(kRoot).begin()) == "b");
  CHECK(after.path(find_child(after, find_child(after, kRoot, "b"), "w")) == "/r/b/w");
  // The directory time stays as it was.
  CHECK(after.modified(kRoot) == tree.modified(kRoot));
  // The old tree is untouched.
  CHECK(tree.allocated(kRoot) == 1450);
  CHECK(find_child(tree, kRoot, "a") != kNoNode);
}

TEST_CASE("a removed file deep inside") {
  const Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const NodeRef y = find_child(tree, a, "y");
  const Pruned pruned = without_subtree(tree, y);
  const NodeRef new_a = find_child(pruned.tree, kRoot, "a");
  CHECK(pruned.parent == new_a);
  CHECK(pruned.tree.allocated(new_a) == 100);
  CHECK(pruned.tree.files(new_a) == 1);
  CHECK(pruned.tree.dirs(new_a) == 1);
  CHECK(pruned.tree.allocated(kRoot) == 1150);
  check_same(pruned.tree, rebuilt_without(tree, y));
}

TEST_CASE("a smaller ancestor moves to its place among its siblings") {
  TreeBuilder builder("/r");
  const NodeRef big = builder.add_dir(kRoot, "big");
  builder.add_file(big, "huge", 1000, 1000);
  builder.add_file(big, "small", 10, 10);
  const NodeRef mid = builder.add_dir(kRoot, "mid");
  builder.add_file(mid, "m", 500, 500);
  builder.add_file(kRoot, "same", 10, 10);
  const Tree tree = std::move(builder).build();
  const NodeRef old_big = find_child(tree, kRoot, "big");
  const Pruned pruned = without_subtree(tree, find_child(tree, old_big, "huge"));
  std::vector<std::string_view> order;
  for (const NodeRef child : pruned.tree.children(kRoot)) order.push_back(pruned.tree.name(child));
  CHECK(order == std::vector<std::string_view>{"mid", "big", "same"});
  check_same(pruned.tree, rebuilt_without(tree, find_child(tree, old_big, "huge")));
}

TEST_CASE("old ids map to the new ones") {
  const Tree tree = test::random_tree(7, 3000);
  const NodeRef node = *tree.children(*tree.children(kRoot).begin()).begin();
  const Pruned pruned = without_subtree(tree, node);
  REQUIRE(pruned.old_of_new.size() == pruned.tree.size());
  for (std::uint32_t i = 0; i < pruned.tree.size(); ++i) {
    const NodeRef old(pruned.old_of_new[i]);
    CHECK(tree.name(old) == pruned.tree.name(NodeRef(i)));
  }
}

TEST_CASE("pruned random trees equal trees built without the subtree") {
  for (std::uint32_t seed = 1; seed <= 20; ++seed) {
    const Tree tree = test::random_tree(seed, 2000);
    for (const std::uint32_t pick : {1u, 7u, 100u, 999u, 1999u}) {
      const NodeRef node(pick % static_cast<std::uint32_t>(tree.size()));
      if (node == kRoot) continue;
      INFO("seed " << seed << " node " << pick);
      const Pruned pruned = without_subtree(tree, node);
      check_same(pruned.tree, rebuilt_without(tree, node));
      CHECK(pruned.tree.path(pruned.parent) == tree.path(tree.parent(node)));
    }
  }
}

TEST_CASE("a cut with a kept file keeps the folder and the file") {
  const Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const NodeRef x = find_child(tree, a, "x");
  const NodeRef b = find_child(tree, kRoot, "b");
  const std::vector<Cut> cuts{{.node = a, .kept = {x}}, {.node = b}};
  const Pruned pruned = without_parts(tree, cuts);
  const Tree& after = pruned.tree;
  CHECK(pruned.parent == kRoot);
  const NodeRef new_a = find_child(after, kRoot, "a");
  REQUIRE(new_a != kNoNode);
  CHECK(find_child(after, kRoot, "b") == kNoNode);
  CHECK(after.child_count(new_a) == 1);
  CHECK(after.allocated(new_a) == tree.allocated(a) - tree.allocated(find_child(tree, a, "y")));
  CHECK(after.files(new_a) == 1);
  CHECK(after.dirs(new_a) == 0);
  CHECK(after.files(kRoot) == 2);
  check_same(after, rebuilt_without_parts(tree, cuts));
}

TEST_CASE("kept nodes retain the first occurrence of each outermost descendant", "[kept]") {
  TreeBuilder builder("/r");
  const auto folder = builder.add_dir(kRoot, "folder");
  const auto nested = builder.add_dir(folder, "nested");
  builder.add_file(nested, "child", 100, 100);
  builder.add_file(folder, "sibling", 40, 40);
  builder.add_file(folder, "remove", 20, 20);
  builder.add_file(kRoot, "outside", 10, 10);
  const Tree tree = std::move(builder).build();
  const auto node = find_child(tree, kRoot, "folder");
  const auto parent = find_child(tree, node, "nested");
  const auto child = find_child(tree, parent, "child");
  const auto sibling = find_child(tree, node, "sibling");
  const auto outside = find_child(tree, kRoot, "outside");
  std::vector<NodeRef> kept{node, kRoot, kNoNode, NodeRef(999), outside};
  SECTION("child first") {
    kept.insert(kept.end(), {child, sibling, child, parent, sibling, parent});
    normalize_kept(tree, node, kept);
    CHECK(kept == std::vector<NodeRef>{sibling, parent});
  }
  SECTION("parent first") {
    kept.insert(kept.end(), {parent, child, parent, sibling, child, sibling});
    normalize_kept(tree, node, kept);
    CHECK(kept == std::vector<NodeRef>{parent, sibling});
  }
  CHECK(removed_by(tree, {.node = node, .kept = kept}).allocated == 20);
}

TEST_CASE("thousands of kept siblings stay in request order", "[kept]") {
  TreeBuilder builder("/r");
  const auto folder = builder.add_dir(kRoot, "folder");
  for (int i = 0; i < 10'000; ++i) builder.add_file(folder, std::to_string(i), 1, 1);
  const Tree tree = std::move(builder).build();
  const auto node = find_child(tree, kRoot, "folder");
  std::vector<NodeRef> expected;
  for (const auto child : tree.children(node)) expected.push_back(child);
  std::ranges::reverse(expected);
  auto kept = expected;
  kept.insert(kept.end(), expected.begin(), expected.end());
  normalize_kept(tree, node, kept);
  CHECK(kept == expected);
}

TEST_CASE("random trees without several parts equal trees built without them") {
  for (std::uint32_t seed = 1; seed <= 30; ++seed) {
    const Tree tree = test::random_tree(seed, 3000);
    std::vector<Cut> cuts;
    std::uint32_t state = seed * 2654435761u;
    const auto next = [&] {
      state = state * 1664525u + 1013904223u;
      return state >> 8;
    };
    for (int attempt = 0; attempt < 12 && cuts.size() < 4; ++attempt) {
      const NodeRef node(1 + next() % static_cast<std::uint32_t>(tree.size() - 1));
      const bool clashes = std::ranges::any_of(cuts, [&](const Cut& cut) {
        return at_or_below(tree, node, cut.node) || at_or_below(tree, cut.node, node);
      });
      if (clashes) continue;
      Cut cut{.node = node};
      for (int k = 0; k < 3; ++k) {
        NodeRef down = node;
        for (int depth = 0; depth < 1 + static_cast<int>(next() % 3); ++depth) {
          if (tree.child_count(down) == 0) break;
          down = NodeRef((*tree.children(down).begin()).value() +
                         static_cast<std::uint32_t>(next() % tree.child_count(down)));
        }
        const bool nested = std::ranges::any_of(cut.kept, [&](NodeRef kept) {
          return at_or_below(tree, down, kept) || at_or_below(tree, kept, down);
        });
        if (down != node && !nested) cut.kept.push_back(down);
      }
      cuts.push_back(std::move(cut));
    }
    INFO("seed " << seed << " cuts " << cuts.size());
    const Pruned pruned = without_parts(tree, cuts);
    check_same(pruned.tree, rebuilt_without_parts(tree, cuts));
    CHECK(pruned.tree.path(pruned.parent) == tree.path(tree.parent(cuts.front().node)));
    for (std::uint32_t i = 0; i < pruned.tree.size(); ++i) {
      CHECK(tree.name(NodeRef(pruned.old_of_new[i])) == pruned.tree.name(NodeRef(i)));
    }
  }
}

TEST_CASE("a cut with kept items does not count the own blocks of the folders that stay") {
  TreeBuilder builder("/r", 4096);
  const NodeRef built_m = builder.add_dir(kRoot, "m", 4096);
  const NodeRef built_d = builder.add_dir(built_m, "d", 4096);
  builder.add_file(built_d, "keep", 100, 100);
  builder.add_file(built_d, "f", 200, 200);
  builder.add_file(builder.add_dir(built_m, "e", 4096), "g", 300, 300);
  const Tree tree = std::move(builder).build();
  const NodeRef tm = find_child(tree, kRoot, "m");
  const NodeRef tkeep = find_child(tree, find_child(tree, tm, "d"), "keep");

  const CutSize whole = removed_by(tree, Cut{.node = tm});
  CHECK(whole.allocated == tree.allocated(tm));
  CHECK(whole.files == 3);
  const CutSize kept = removed_by(tree, Cut{.node = tm, .kept = {tkeep}});
  CHECK(kept.allocated == 200 + 4096 + 300);
  CHECK(kept.files == 2);
  CHECK(kept.allocated < tree.allocated(tm) - tree.allocated(tkeep));
}

TEST_CASE("what a cut removes is what the root loses") {
  for (std::uint32_t seed = 1; seed <= 30; ++seed) {
    const Tree tree = test::random_tree(seed, 2000);
    std::uint32_t state = seed * 2246822519u;
    const auto next = [&] {
      state = state * 1664525u + 1013904223u;
      return state >> 8;
    };
    const NodeRef node(1 + next() % static_cast<std::uint32_t>(tree.size() - 1));
    Cut cut{.node = node};
    for (int k = 0; k < 3; ++k) {
      NodeRef down = node;
      for (int depth = 0; depth < 1 + static_cast<int>(next() % 4); ++depth) {
        if (tree.child_count(down) == 0) break;
        down = NodeRef((*tree.children(down).begin()).value() +
                       static_cast<std::uint32_t>(next() % tree.child_count(down)));
      }
      const bool nested = std::ranges::any_of(cut.kept, [&](NodeRef kept) {
        return at_or_below(tree, down, kept) || at_or_below(tree, kept, down);
      });
      if (down != node && !nested) cut.kept.push_back(down);
    }
    INFO("seed " << seed << " kept " << cut.kept.size());
    const CutSize size = removed_by(tree, cut);
    const Pruned pruned = without_parts(tree, std::span(&cut, 1));
    CHECK(size.allocated == tree.allocated(kRoot) - pruned.tree.allocated(kRoot));
    CHECK(size.logical == tree.logical(kRoot) - pruned.tree.logical(kRoot));
    CHECK(size.files == tree.files(kRoot) - pruned.tree.files(kRoot));
  }
}

TEST_CASE("cuts that do not fit are refused") {
  const Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const NodeRef x = find_child(tree, a, "x");
  const NodeRef b = find_child(tree, kRoot, "b");
  const NodeRef w = find_child(tree, b, "w");
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{}));
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{{.node = kRoot}}));
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{{.node = a}, {.node = x}}));
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{{.node = a}, {.node = a}}));
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{{.node = a, .kept = {w}}}));
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{{.node = a, .kept = {a}}}));
  CHECK_THROWS(without_parts(tree, std::vector<Cut>{{.node = kRoot, .kept = {a, x}}}));
}

TEST_CASE("the root cannot be removed") {
  const Tree tree = test::sample_tree();
  CHECK_THROWS(without_subtree(tree, kRoot));
  CHECK_THROWS(without_subtree(tree, NodeRef(1000)));
}

// Run by hand: tree_tests "[.bench]"
TEST_CASE("update cost on 6 M nodes", "[.bench]") {
  const auto built = std::chrono::steady_clock::now();
  const Tree tree = test::random_tree(42, 6'000'000);
  std::printf(
      "built %zu nodes in %.0f ms\n", tree.size(),
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - built).count());
  const NodeRef node = *tree.children(*tree.children(kRoot).begin()).begin();
  std::vector<double> times;
  for (int run = 0; run < 5; ++run) {
    const auto start = std::chrono::steady_clock::now();
    const Pruned pruned = without_subtree(tree, node);
    times.push_back(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count());
    CHECK(pruned.tree.size() < tree.size());
  }
  std::ranges::sort(times);
  std::printf("without_subtree on %zu nodes: median %.1f ms, min %.1f, max %.1f\n", tree.size(),
              times[2], times[0], times[4]);

  // 20 folders of the second level, each with its largest child kept.
  std::vector<Cut> cuts;
  for (const NodeRef top : tree.children(kRoot)) {
    for (const NodeRef folder : tree.children(top)) {
      if (cuts.size() == 20) break;
      if (!tree.is_dir(folder) || tree.child_count(folder) == 0) continue;
      cuts.push_back(Cut{.node = folder, .kept = {*tree.children(folder).begin()}});
    }
  }
  times.clear();
  std::size_t left = 0;
  for (int run = 0; run < 5; ++run) {
    const auto start = std::chrono::steady_clock::now();
    const Pruned pruned = without_parts(tree, cuts);
    times.push_back(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count());
    left = pruned.tree.size();
  }
  std::ranges::sort(times);
  std::printf(
      "without_parts, %zu cuts with a kept node each, %zu -> %zu nodes: median %.1f ms, "
      "min %.1f, max %.1f\n",
      cuts.size(), tree.size(), left, times[2], times[0], times[4]);
}

}  // namespace
}  // namespace maior::tree
