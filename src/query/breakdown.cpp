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

Breakdown breakdown(const tree::Tree& tree, NodeRef node, std::span<const std::int8_t> groups,
                    UnixTime reference) {
  Breakdown sums{};
  if (!tree.contains(node)) return sums;
  const AgeScale scale(reference);
  for (tree::ChildRange level(node.value(), node.value() + 1); !level.empty();
       level = tree.next_level(level)) {
    for (const NodeRef n : level) {
      auto allocated = tree.allocated(n);
      auto logical = tree.logical(n);
      GroupTotals& age = sums.ages[scale.slot(tree.modified(n))];
      const int group = groups[n.value()];
      if (group == kNoGroup) {
        // Only a directory's own bytes belong to its age class.
        for (const NodeRef child : tree.children(n)) {
          allocated -= tree.allocated(child);
          logical -= tree.logical(child);
        }
      } else {
        GroupTotals& totals = sums.groups[static_cast<std::size_t>(group)];
        totals.allocated += allocated;
        totals.logical += logical;
        ++totals.files;
        ++age.files;
      }
      age.allocated += allocated;
      age.logical += logical;
    }
  }
  return sums;
}

}  // namespace maior::query
