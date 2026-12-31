#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "query/metric.h"
#include "tree/tree.h"

namespace maior::query {

struct Ancestor {
  tree::NodeRef node;
  std::string_view name;
};

struct NodeInfo {
  tree::NodeRef node;
  std::string_view name;
  std::string path;
  tree::NodeKind kind = tree::NodeKind::file;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::optional<UnixTime> created;
  std::optional<UnixTime> modified;
  std::vector<Ancestor> ancestors;  // root first, without the node
};

// Views point into the tree.
[[nodiscard]] std::optional<NodeInfo> node_info(const tree::Tree& tree, tree::NodeRef node);

struct ChildrenPage {
  std::size_t total = 0;
  std::size_t offset = 0;
  std::vector<tree::NodeRef> items;
};

// Largest first by the metric; equal values keep the tree order (by allocated size).
[[nodiscard]] std::optional<ChildrenPage> children_page(const tree::Tree& tree, tree::NodeRef node,
                                                        std::size_t offset, std::size_t limit,
                                                        Metric metric = Metric::allocated);

// The names below the root on the way to an absolute path; nullopt when the path is not the root
// or inside it. "." and ".." are resolved as text; on Windows '\\' also separates names.
[[nodiscard]] std::optional<std::vector<std::string_view>> parts_below(std::string_view root,
                                                                       std::string_view path);

// An absolute path, matched name by name from the root. "." and ".." are resolved as text.
[[nodiscard]] std::optional<tree::NodeRef> resolve(const tree::Tree& tree, std::string_view path);

// The same lookup in input order, with kNoNode for misses. Searches each
// parent's children once, keeping only names requested by this batch.
[[nodiscard]] std::vector<tree::NodeRef> resolve_many(const tree::Tree& tree,
                                                      std::span<const std::string_view> paths);

}  // namespace maior::query
