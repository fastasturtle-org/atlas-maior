#include "query/breakdown.h"

namespace maior::query {

using tree::NodeRef;

std::vector<std::int8_t> file_groups(const tree::Tree& tree) {
  std::vector<std::int8_t> groups(tree.size(), static_cast<std::int8_t>(kNoGroup));
  for (std::uint32_t index = 0; index < tree.size(); ++index) {
    const NodeRef dir(index);
    if (!tree.is_dir(dir)) continue;
    for (const NodeRef child : tree.children(dir)) {
      if (tree.is_dir(child)) continue;
      groups[child.value()] = static_cast<std::int8_t>(group_of(tree.name(child), tree.name(dir)));
    }
  }
  if (!tree.empty() && !tree.is_dir(tree::kRoot)) {
    groups[0] = static_cast<std::int8_t>(group_of(tree.name(tree::kRoot)));
  }
  return groups;
}

Breakdown breakdown(const tree::Tree& tree, NodeRef node, std::span<const std::int8_t> groups) {
  Breakdown sums{};
  if (!tree.contains(node)) return sums;
  for (tree::ChildRange level(node.value(), node.value() + 1); !level.empty();
       level = tree.next_level(level)) {
    for (const NodeRef n : level) {
      const int group = groups[n.value()];
      if (group == kNoGroup) continue;
      GroupTotals& totals = sums[static_cast<std::size_t>(group)];
      totals.allocated += tree.allocated(n);
      totals.logical += tree.logical(n);
      ++totals.files;
    }
  }
  return sums;
}

AgeBreakdown age_breakdown(const tree::Tree& tree, NodeRef node, UnixTime reference) {
  AgeBreakdown sums{};
  if (!tree.contains(node)) return sums;
  // Each node adds its subtree size to its class, and a directory takes the sizes of its children
  // back from its own class, so it keeps only its own size. Level by level, in tree order.
  struct Children {
    tree::ChildRange nodes;
    std::size_t slot = 0;
  };
  const AgeScale scale(reference);
  std::vector<Children> level;
  std::vector<Children> next;
  const auto add = [&](NodeRef n) {
    const std::size_t slot = scale.slot(tree.modified(n));
    GroupTotals& totals = sums[slot];
    totals.allocated += tree.allocated(n);
    totals.logical += tree.logical(n);
    if (!tree.is_dir(n)) {
      ++totals.files;
    } else if (tree.child_count(n) > 0) {
      next.push_back({.nodes = tree.children(n), .slot = slot});
    }
  };
  add(node);
  while (!next.empty()) {
    level.swap(next);
    next.clear();
    for (const Children& children : level) {
      std::uint64_t allocated = 0;
      std::uint64_t logical = 0;
      for (const NodeRef child : children.nodes) {
        allocated += tree.allocated(child);
        logical += tree.logical(child);
        add(child);
      }
      sums[children.slot].allocated -= allocated;
      sums[children.slot].logical -= logical;
    }
  }
  return sums;
}

}  // namespace maior::query
