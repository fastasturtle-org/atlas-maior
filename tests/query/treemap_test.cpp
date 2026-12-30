#include "query/treemap.h"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <format>
#include <map>
#include <numeric>
#include <vector>

#include "support/sample_tree.h"
#include "tree/builder.h"

namespace maior::query {
namespace {

using tree::kNoNode;
using tree::kRoot;
using tree::NodeRef;
using tree::TreeBuilder;
using treemap::Rect;

constexpr double kEpsilon = 1e-6;

TreemapResult map_of(const tree::Tree& tree, NodeRef node, TreemapRequest request) {
  return treemap(tree, node, request);
}

bool inside(const Rect& inner, const Rect& outer) {
  return inner.x >= outer.x - kEpsilon && inner.y >= outer.y - kEpsilon &&
         inner.x + inner.w <= outer.x + outer.w + kEpsilon &&
         inner.y + inner.h <= outer.y + outer.h + kEpsilon;
}

double overlap(const Rect& a, const Rect& b) {
  const double w = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
  const double h = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
  return w > 0 && h > 0 ? w * h : 0;
}

TEST_CASE("the first rect is the node itself") {
  const tree::Tree tree = test::sample_tree();
  const auto map = map_of(tree, kRoot, {.width = 800, .height = 600});
  REQUIRE_FALSE(map.rects.empty());
  const MapRect& first = map.rects.front();
  CHECK(first.node == kRoot);
  CHECK(first.parent == kNoNode);
  CHECK(first.depth == 0);
  CHECK(first.kind == RectKind::dir);
  CHECK(first.color == kNoGroup);
  CHECK(first.box == Rect{0, 0, 800, 600});
  CHECK_FALSE(map.truncated);
  // b, a, z, w, y, x; "empty" has no size and so no rect.
  CHECK(map.rects.size() == 7);
}

TEST_CASE("areas follow sizes") {
  TreeBuilder builder("/t");
  builder.add_file(kRoot, "big.jpg", 3'000'000, 3'000'000);
  builder.add_file(kRoot, "small.jpg", 1'000'000, 1'000'000);
  const tree::Tree tree = std::move(builder).build();
  const auto map = map_of(tree, kRoot, {.width = 50, .height = 26, .min_px = 1});
  REQUIRE(map.rects.size() == 3);
  CHECK(map.rects[1].box.area() == Catch::Approx(3 * map.rects[2].box.area()));
  CHECK(map.rects[1].box.area() + map.rects[2].box.area() == Catch::Approx(50.0 * 26.0));
  CHECK(map.rects[1].color == group_of("x.jpg"));
  CHECK(map.labels.empty());
}

TEST_CASE("small children join one other rect") {
  TreeBuilder builder("/t");
  builder.add_file(kRoot, "large", 1'000'000, 1'000'000);
  for (int i = 0; i < 10000; ++i) builder.add_file(kRoot, std::format("s{}", i), 1, 1);
  const tree::Tree tree = std::move(builder).build();
  const auto map = map_of(tree, kRoot, {.width = 200, .height = 200});
  REQUIRE(map.rects.size() == 3);
  CHECK(tree.name(map.rects[1].node) == "large");
  const MapRect& other = map.rects[2];
  CHECK(other.kind == RectKind::other);
  CHECK(other.node == kNoNode);
  CHECK(other.parent == kRoot);
  CHECK(other.depth == 1);
  CHECK(other.color == kNoGroup);
  CHECK(other.box.area() > 0);
}

TEST_CASE("a directory of only tiny children is one other rect") {
  TreeBuilder builder("/t");
  for (int i = 0; i < 1000; ++i) builder.add_file(kRoot, std::format("s{}", i), 1, 1);
  const tree::Tree tree = std::move(builder).build();
  const auto map = map_of(tree, kRoot, {.width = 40, .height = 20, .min_px = 4});
  REQUIRE(map.rects.size() == 2);
  CHECK(map.rects[1].kind == RectKind::other);
  CHECK(map.rects[1].box == Rect{0, 0, 40, 20});
}

TEST_CASE("the rect limit cuts and says so") {
  const tree::Tree tree = test::random_tree(11, 20000);
  const auto full = map_of(tree, kRoot, {.width = 1600, .height = 900, .min_px = 1});
  REQUIRE(full.rects.size() > 200);
  CHECK_FALSE(full.truncated);
  const auto cut =
      map_of(tree, kRoot, {.width = 1600, .height = 900, .min_px = 1, .max_rects = 100});
  CHECK(cut.rects.size() <= 100);
  CHECK(cut.truncated);
  const auto one = map_of(tree, kRoot, {.width = 1600, .height = 900, .max_rects = 1});
  CHECK(one.rects.size() == 1);
  CHECK(one.truncated);
}

TEST_CASE("the files metric sizes by the number of files") {
  TreeBuilder builder("/t");
  const NodeRef many = builder.add_dir(kRoot, "many");
  for (int i = 0; i < 3; ++i) builder.add_file(many, std::format("f{}", i), 1, 1);
  builder.add_file(kRoot, "big", 1'000'000, 1'000'000);
  const tree::Tree tree = std::move(builder).build();
  CHECK(metric_value(tree, kRoot, Metric::files) == 4);
  const auto map =
      map_of(tree, kRoot, {.width = 100, .height = 100, .min_px = 0, .metric = Metric::files});
  REQUIRE(map.rects.size() == 6);
  CHECK(tree.name(map.rects[1].node) == "many");
  CHECK(map.rects[1].box.area() == Catch::Approx(3 * map.rects[2].box.area()));
}

TEST_CASE("a cut keeps the largest rects, not whole levels of one region") {
  const tree::Tree tree = test::random_tree(5, 20000);
  const TreemapRequest request{.width = 1260, .height = 930, .min_px = 1};
  const auto full = map_of(tree, kRoot, request);
  REQUIRE(full.rects.size() > 500);
  TreemapRequest limited = request;
  limited.max_rects = 300;
  const auto cut = map_of(tree, kRoot, limited);
  CHECK(cut.truncated);
  REQUIRE(cut.rects.size() == 300);
  double smallest_kept = 1e18;
  for (std::size_t i = 0; i < cut.rects.size(); ++i) {
    CHECK(cut.rects[i].node == full.rects[i].node);
    CHECK(cut.rects[i].box == full.rects[i].box);
    smallest_kept = std::min(smallest_kept, cut.rects[i].box.area());
  }
  for (std::size_t i = cut.rects.size(); i < full.rects.size(); ++i) {
    CHECK(full.rects[i].box.area() <= smallest_kept * (1 + 1e-9));
  }
}

// /t/one/two/three/{a,b} plus /t/x: one, two and three form a chain.
tree::Tree with_chain() {
  TreeBuilder builder("/t");
  const NodeRef one = builder.add_dir(kRoot, "one");
  const NodeRef two = builder.add_dir(one, "two");
  const NodeRef three = builder.add_dir(two, "three");
  builder.add_file(three, "a.jpg", 600, 600);
  builder.add_file(three, "b.jpg", 200, 200);
  builder.add_file(kRoot, "x.jpg", 200, 200);
  return std::move(builder).build();
}

TEST_CASE("collapse draws a chain of single directories as one rect") {
  const tree::Tree tree = with_chain();
  const NodeRef one = test::find_child(tree, kRoot, "one");
  const NodeRef two = test::find_child(tree, one, "two");
  const NodeRef three = test::find_child(tree, two, "three");
  const TreemapRequest request{.width = 100, .height = 100, .min_px = 0, .collapse = true};
  const auto map = map_of(tree, kRoot, request);
  REQUIRE(map.rects.size() == 5);  // root, one, a, x, b
  CHECK(map.rects[1].node == one);
  CHECK(map.rects[1].depth == 1);
  REQUIRE(map.chains.size() == 1);
  CHECK(map.chains[0].top == one);
  CHECK(map.chains[0].members == std::vector<NodeRef>{two, three});
  double inside_one = 0;
  for (const MapRect& rect : map.rects) {
    if (rect.parent != one) continue;
    CHECK(rect.depth == 4);
    CHECK(tree.parent(rect.node) == three);
    inside_one += rect.box.area();
  }
  CHECK(inside_one == Catch::Approx(map.rects[1].box.area()));

  const auto plain = map_of(tree, kRoot, {.width = 100, .height = 100, .min_px = 0});
  CHECK(plain.rects.size() == 7);
  CHECK(plain.chains.empty());
}

TEST_CASE("a label size labels every big rect and every chain member") {
  const tree::Tree tree = with_chain();
  const NodeRef one = test::find_child(tree, kRoot, "one");
  const auto map = map_of(tree, kRoot,
                          {.width = 100,
                           .height = 100,
                           .min_px = 0,
                           .collapse = true,
                           .label_size = LabelSize{.width = 30, .height = 30}});
  std::vector<std::string_view> names;
  for (const NodeRef label : map.labels) names.push_back(tree.name(label));
  // x.jpg is 20 % of the area: under 30 px on one side.
  CHECK(names == std::vector<std::string_view>{"/t", "one", "two", "three", "a.jpg"});
  CHECK(map.labels[1] == one);
  for (const MapRect& rect : map.rects) {
    const bool big = rect.box.w >= 30 && rect.box.h >= 30;
    CHECK(std::ranges::contains(map.labels, rect.node) == big);
  }
}

TEST_CASE("the children fill every directory, and no label size means no labels") {
  const tree::Tree tree = test::random_tree(3, 3000);
  const auto map = map_of(tree, kRoot, {.width = 800, .height = 600, .min_px = 1});
  CHECK(map.labels.empty());
  std::map<NodeRef, double> area;
  std::map<NodeRef, Rect> box;
  for (const MapRect& rect : map.rects) {
    if (rect.node != kNoNode) box[rect.node] = rect.box;
    if (rect.parent != kNoNode) area[rect.parent] += rect.box.area();
  }
  for (const auto& [parent, sum] : area) CHECK(sum == Catch::Approx(box[parent].area()));
}

TEST_CASE("the logical metric orders and sizes by logical size") {
  TreeBuilder builder("/t");
  builder.add_file(kRoot, "a", 100, 1);
  builder.add_file(kRoot, "b", 1, 300);
  const tree::Tree tree = std::move(builder).build();
  const auto map =
      map_of(tree, kRoot, {.width = 50, .height = 26, .min_px = 0, .metric = Metric::logical});
  REQUIRE(map.rects.size() == 3);
  CHECK(tree.name(map.rects[1].node) == "b");
  CHECK(map.rects[1].box.area() == Catch::Approx(300 * map.rects[2].box.area()));
}

TEST_CASE("a file, an unknown node and a zero box") {
  const tree::Tree tree = test::sample_tree();
  const NodeRef z = test::find_child(tree, kRoot, "z");
  const auto file = map_of(tree, z, {.width = 300, .height = 200});
  REQUIRE(file.rects.size() == 1);
  CHECK(file.rects[0].kind == RectKind::file);
  CHECK(map_of(tree, NodeRef(1000), {.width = 300, .height = 200}).rects.empty());
  // A 1 px box is below min_px: no children.
  CHECK(map_of(tree, kRoot, {.width = 1, .height = 1}).rects.size() == 1);
}

TEST_CASE("the color key is a parameter") {
  const tree::Tree tree = test::sample_tree();
  const auto map = map_of(
      tree, kRoot, {.width = 800, .height = 600, .color_key = [](const tree::Tree& t, NodeRef n) {
                      return static_cast<int>(t.name(n).size());
                    }});
  CHECK(map.rects[0].color == 2);  // "/r"
  CHECK(map.rects[1].color == 1);  // "b"
}

TEST_CASE("the same input gives the same rects, ties in tree order") {
  TreeBuilder builder("/t");
  for (int i = 0; i < 50; ++i) builder.add_file(kRoot, std::format("f{:02}", i), 1000, 1000);
  const tree::Tree tree = std::move(builder).build();
  const TreemapRequest request{.width = 640, .height = 480, .min_px = 1};
  const auto first = map_of(tree, kRoot, request);
  const auto second = map_of(tree, kRoot, request);
  REQUIRE(first.rects.size() == 51);
  for (std::size_t i = 0; i < first.rects.size(); ++i) {
    CHECK(first.rects[i].node == second.rects[i].node);
    CHECK(first.rects[i].box == second.rects[i].box);
  }
  for (std::size_t i = 2; i < first.rects.size(); ++i) {
    CHECK(tree.name(first.rects[i - 1].node) < tree.name(first.rects[i].node));
  }
  const auto logical =
      map_of(tree, kRoot, {.width = 640, .height = 480, .min_px = 1, .metric = Metric::logical});
  for (std::size_t i = 0; i < first.rects.size(); ++i) {
    CHECK(logical.rects[i].node == first.rects[i].node);
  }
}

TEST_CASE("the rects do not depend on the order the children were added") {
  // Equal sizes in two folders; the second tree gets the same nodes in reverse order.
  const auto build = [](bool reverse) {
    TreeBuilder builder("/t");
    std::vector<int> order(30);
    std::ranges::iota(order, 0);
    if (reverse) std::ranges::reverse(order);
    const NodeRef a = builder.add_dir(kRoot, "a");
    const NodeRef b = builder.add_dir(kRoot, "b");
    for (const int i : order) {
      builder.add_file(i % 2 == 0 ? a : b, std::format("f{:02}", i), i < 20 ? 4096 : 0, 1000);
      builder.add_file(kRoot, std::format("g{:02}", i), 4096, 1000);
    }
    return std::move(builder).build();
  };
  const tree::Tree forward = build(false);
  const tree::Tree backward = build(true);
  for (const Metric metric : {Metric::allocated, Metric::logical, Metric::files}) {
    const TreemapRequest request{.width = 333, .height = 222, .min_px = 1, .metric = metric};
    const auto one = map_of(forward, kRoot, request);
    const auto two = map_of(backward, kRoot, request);
    REQUIRE(one.rects.size() == two.rects.size());
    for (std::size_t i = 0; i < one.rects.size(); ++i) {
      CHECK(one.rects[i].node == two.rects[i].node);
      CHECK(one.rects[i].box == two.rects[i].box);
      if (one.rects[i].node != kNoNode) {
        CHECK(forward.name(one.rects[i].node) == backward.name(two.rects[i].node));
      }
    }
  }
}

TEST_CASE("the children fill a 1 px parent box exactly") {
  const tree::Tree tree = test::sample_tree();
  const auto map = map_of(tree, kRoot, {.width = 1, .height = 1, .min_px = 0});
  CHECK(map.labels.empty());
  std::map<NodeRef, double> area;
  std::map<NodeRef, Rect> box;
  for (const MapRect& rect : map.rects) {
    if (rect.node != kNoNode) box[rect.node] = rect.box;
    if (rect.parent != kNoNode) area[rect.parent] += rect.box.area();
  }
  CHECK(box[kRoot] == Rect{0, 0, 1, 1});
  for (const auto& [parent, sum] : area) CHECK(sum == Catch::Approx(box[parent].area()));
  for (const MapRect& rect : map.rects) {
    if (rect.parent != kNoNode) CHECK(inside(rect.box, box[rect.parent]));
  }
}

TEST_CASE("properties hold on random trees") {
  const auto seed = GENERATE(range(1U, 9U));
  const tree::Tree tree = test::random_tree(seed, 3000 + seed * 500);
  const double min_px = seed % 3;
  const auto map = map_of(tree, kRoot, {.width = 1600, .height = 900, .min_px = min_px});
  INFO("seed " << seed);
  CHECK_FALSE(map.truncated);
  std::map<NodeRef, std::size_t> index;
  std::map<NodeRef, std::vector<std::size_t>> children;
  for (std::size_t i = 0; i < map.rects.size(); ++i) {
    const MapRect& rect = map.rects[i];
    if (rect.node != kNoNode) index[rect.node] = i;
    if (i == 0) continue;
    // Paint order: the parent came first.
    REQUIRE(index.contains(rect.parent));
    const MapRect& parent = map.rects[index[rect.parent]];
    CHECK(rect.depth == parent.depth + 1);
    CHECK(inside(rect.box, parent.box));
    if (rect.kind != RectKind::other) {
      CHECK(tree.parent(rect.node) == rect.parent);
      CHECK(rect.box.w >= min_px - kEpsilon);
      CHECK(rect.box.h >= min_px - kEpsilon);
    }
    children[rect.parent].push_back(i);
  }
  for (const auto& [parent, list] : children) {
    double area = 0;
    for (std::size_t a = 0; a < list.size(); ++a) {
      area += map.rects[list[a]].box.area();
      for (std::size_t b = a + 1; b < list.size(); ++b) {
        CHECK(overlap(map.rects[list[a]].box, map.rects[list[b]].box) < kEpsilon);
      }
    }
    // The children fill the box of their directory.
    CHECK(area == Catch::Approx(map.rects[index[parent]].box.area()));
  }
}

constexpr UnixTime kScanEnd = 1'800'000'000;
constexpr UnixTime kDay = kSecondsPerDay;

TEST_CASE("each rect has the age class of its modified time") {
  TreeBuilder builder("/t");
  builder.add_file(kRoot, "new", 400, 1, {.modified = kScanEnd - kDay});
  builder.add_file(kRoot, "year", 300, 1, {.modified = kScanEnd - 400 * kDay});
  builder.add_file(kRoot, "none", 200, 1);
  const NodeRef dir = builder.add_dir(kRoot, "dir", 0, {.modified = kScanEnd});
  builder.add_file(dir, "inside", 100, 1, {.modified = kScanEnd - 40 * kDay});
  const tree::Tree tree = std::move(builder).build();
  const auto map =
      map_of(tree, kRoot, {.width = 200, .height = 200, .min_px = 0, .age_reference = kScanEnd});
  std::map<std::string, int> ages;
  for (const MapRect& rect : map.rects) ages[std::string(tree.name(rect.node))] = rect.age;
  CHECK(ages["new"] == 0);
  CHECK(ages["year"] == 4);
  CHECK(ages["none"] == kUnknownAge);
  CHECK(ages["dir"] == 2);
  CHECK(ages["inside"] == 2);
  CHECK(ages["/t"] == 0);
}

TEST_CASE("a small items rect has the age of the newest item it joins") {
  TreeBuilder builder("/t");
  builder.add_file(kRoot, "large", 1'000'000, 1, {.modified = kScanEnd});
  for (int i = 0; i < 1000; ++i) {
    builder.add_file(kRoot, std::format("s{}", i), 1, 1, {.modified = kScanEnd - 400 * kDay});
  }
  builder.add_file(kRoot, "recent", 1, 1, {.modified = kScanEnd - 20 * kDay});
  builder.add_file(kRoot, "future", 1, 1, {.modified = kScanEnd + 2 * kDay});
  builder.add_file(kRoot, "unknown", 1, 1);
  const tree::Tree tree = std::move(builder).build();
  const auto map = map_of(tree, kRoot, {.width = 200, .height = 200, .age_reference = kScanEnd});
  REQUIRE(map.rects.size() == 3);
  CHECK(map.rects[2].kind == RectKind::other);
  CHECK(map.rects[2].age == 1);
}

TEST_CASE("small items without a believable time have no age") {
  TreeBuilder builder("/t");
  builder.add_file(kRoot, "large", 1'000'000, 1, {.modified = kScanEnd});
  for (int i = 0; i < 100; ++i) builder.add_file(kRoot, std::format("s{}", i), 1, 1);
  builder.add_file(kRoot, "future", 1, 1, {.modified = kScanEnd + 2 * kDay});
  const tree::Tree tree = std::move(builder).build();
  const auto map = map_of(tree, kRoot, {.width = 200, .height = 200, .age_reference = kScanEnd});
  REQUIRE(map.rects.size() == 3);
  CHECK(map.rects[2].age == kUnknownAge);
}

TEST_CASE("the top of a chain has the age of the newest file in it") {
  TreeBuilder builder("/t");
  const NodeRef two =
      builder.add_dir(builder.add_dir(kRoot, "one", 0, {.modified = 1}), "two", 0, {.modified = 1});
  builder.add_file(two, "a", 10, 1, {.modified = kScanEnd - 2000 * kDay});
  builder.add_file(two, "b", 10, 1, {.modified = kScanEnd - 100 * kDay});
  builder.add_file(kRoot, "x", 10, 1, {.modified = kScanEnd});
  const tree::Tree tree = std::move(builder).build();
  const auto map = map_of(
      tree, kRoot,
      {.width = 100, .height = 100, .min_px = 0, .collapse = true, .age_reference = kScanEnd});
  REQUIRE(map.rects.size() == 5);  // root, one, a, b, x
  const auto top =
      std::ranges::find(map.rects, test::find_child(tree, kRoot, "one"), &MapRect::node);
  REQUIRE(top != map.rects.end());
  CHECK(top->age == 2);
}

}  // namespace
}  // namespace maior::query
