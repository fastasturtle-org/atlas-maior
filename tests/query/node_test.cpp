#include "query/node.h"

#include <catch2/catch_test_macros.hpp>
#include <vector>

#include "support/sample_tree.h"

namespace maior::query {
namespace {

using test::find_child;
using tree::kRoot;
using tree::NodeRef;

TEST_CASE("node info has the sizes, the path and the ancestors") {
  const tree::Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const NodeRef y = find_child(tree, a, "y");
  const auto info = node_info(tree, y);
  REQUIRE(info);
  CHECK(info->name == "y");
  CHECK(info->path == "/r/a/y");
  CHECK(info->kind == tree::NodeKind::file);
  CHECK(info->allocated == 300);
  CHECK(info->logical == 250);
  CHECK(info->files == 1);
  CHECK(info->dirs == 0);
  CHECK(info->created == 30U);
  CHECK(info->modified == 300U);
  REQUIRE(info->ancestors.size() == 2);
  CHECK(info->ancestors[0].node == kRoot);
  CHECK(info->ancestors[0].name == "/r");
  CHECK(info->ancestors[1].node == a);
  CHECK(info->ancestors[1].name == "a");

  const auto root = node_info(tree, kRoot);
  REQUIRE(root);
  CHECK(root->ancestors.empty());
  CHECK(root->dirs == 3);
  CHECK(root->modified == 300U);
  const auto z = node_info(tree, find_child(tree, kRoot, "z"));
  REQUIRE(z);
  CHECK_FALSE(z->created);
  CHECK_FALSE(z->modified);
  CHECK_FALSE(node_info(tree, NodeRef(99)));
  CHECK_FALSE(node_info(tree, tree::kNoNode));
}

TEST_CASE("children come in pages") {
  const tree::Tree tree = test::random_tree(7, 500);
  const std::size_t total = tree.child_count(kRoot);
  REQUIRE(total > 5);
  std::vector<NodeRef> all;
  for (const NodeRef child : tree.children(kRoot)) all.push_back(child);

  const auto page = children_page(tree, kRoot, 2, 3);
  REQUIRE(page);
  CHECK(page->total == total);
  CHECK(page->offset == 2);
  CHECK(std::vector<NodeRef>(page->items.begin(), page->items.end()) ==
        std::vector<NodeRef>(all.begin() + 2, all.begin() + 5));

  const auto tail = children_page(tree, kRoot, total - 1, 10);
  CHECK(tail->items.size() == 1);
  const auto past = children_page(tree, kRoot, total + 5, 10);
  CHECK(past->items.empty());
  CHECK(past->total == total);
  const auto none = children_page(tree, kRoot, 0, 0);
  CHECK(none->items.empty());

  const NodeRef file = find_child(tree, kRoot, std::string(tree.name(all.back())));
  CHECK(children_page(tree, file, 0, 10)->total == 0);
  CHECK_FALSE(children_page(tree, NodeRef(100000), 0, 10));
}

TEST_CASE("children pages follow the metric, ties in tree order") {
  const tree::Tree tree = test::sample_tree();
  const auto names = [&](Metric metric, std::size_t offset, std::size_t limit) {
    std::vector<std::string_view> list;
    // A local: MSVC does not yet keep a temporary of the range alive for the loop (C++23).
    const auto page = children_page(tree, kRoot, offset, limit, metric);
    for (const NodeRef child : page->items) {
      list.push_back(tree.name(child));
    }
    return list;
  };
  CHECK(names(Metric::files, 0, 10) == std::vector<std::string_view>{"a", "b", "z"});
  CHECK(names(Metric::files, 1, 1) == std::vector<std::string_view>{"b"});
  CHECK(names(Metric::logical, 0, 10) == std::vector<std::string_view>{"a", "z", "b"});
  CHECK(names(Metric::files, 5, 10).empty());
  CHECK(children_page(tree, kRoot, 0, 10, Metric::files)->total == 3);
}

TEST_CASE("a path resolves name by name") {
  const tree::Tree tree = test::sample_tree();
  const NodeRef a = find_child(tree, kRoot, "a");
  const NodeRef empty = find_child(tree, a, "empty");
  CHECK(resolve(tree, "/r") == kRoot);
  CHECK(resolve(tree, "/r/") == kRoot);
  CHECK(resolve(tree, "/r/a/empty") == empty);
  CHECK(resolve(tree, "/r/a/empty/") == empty);
  CHECK(resolve(tree, "/r/./a/../a/empty") == empty);
  CHECK(resolve(tree, "//r//a") == a);
  CHECK_FALSE(resolve(tree, "/r/a/nothing"));
  CHECK_FALSE(resolve(tree, "/r/a/x/deeper"));
  CHECK_FALSE(resolve(tree, "/other"));
  CHECK_FALSE(resolve(tree, "/r/.."));
  CHECK_FALSE(resolve(tree, "/rr/a"));
  CHECK_FALSE(resolve(tree, "r/a"));
  CHECK_FALSE(resolve(tree, ""));
}

TEST_CASE("batch resolution agrees with individual lookups for mixed depths and misses") {
  const tree::Tree tree = test::sample_tree();
  const std::vector<std::string_view> paths{"/r/a/y",
                                            "/r",
                                            "/r/a/empty",
                                            "/r/./a/../a/empty",
                                            "//r//a",
                                            "/r/a/x/deeper",
                                            "/r/a/missing",
                                            "/rr/a",
                                            "/r/z",
                                            "r/a",
                                            "",
                                            "/r/b",
                                            "/r/a/y",
                                            "/r/A/y"};
  const auto found = resolve_many(tree, paths);
  REQUIRE(found.size() == paths.size());
  for (std::size_t i = 0; i < paths.size(); ++i) {
    INFO(paths[i]);
    CHECK(found[i] == resolve(tree, paths[i]).value_or(tree::kNoNode));
  }
  CHECK(resolve_many(tree, {}).empty());
  CHECK(resolve_many(tree, std::span(paths).first(1)) == std::vector<NodeRef>{found.front()});
}

}  // namespace
}  // namespace maior::query
