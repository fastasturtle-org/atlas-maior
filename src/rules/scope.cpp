#include "rules/scope.h"

#include <algorithm>
#include <iterator>
#include <span>

namespace maior::rules {

Subtree::Subtree(const tree::Tree& tree, tree::NodeRef folder) : folder_(folder) {
  if (!tree.contains(folder)) return;
  for (tree::ChildRange level(folder.value(), folder.value() + 1); !level.empty();
       level = tree.next_level(level)) {
    const std::uint32_t first = (*level.begin()).value();
    runs_.emplace_back(first, first + static_cast<std::uint32_t>(level.size()));
  }
}

bool Subtree::contains(tree::NodeRef node) const {
  const std::uint32_t id = node.value();
  const auto after =
      std::ranges::upper_bound(runs_, id, {}, &std::pair<std::uint32_t, std::uint32_t>::first);
  return after != runs_.begin() && id < std::prev(after)->second;
}

std::vector<RuleCount> counts_in(const Index& index, const tree::Tree& tree,
                                 const Subtree& folder) {
  if (folder.whole()) return {index.counts().begin(), index.counts().end()};
  std::vector<RuleCount> counts(index.counts().size());
  const std::span<const Match> matches = index.matches();
  for (const auto& [first, end] : folder.runs()) {
    for (auto it = std::ranges::lower_bound(matches, first, {}, &Match::node);
         it != matches.end() && it->node < end; ++it) {
      RuleCount& count = counts[it->rule];
      ++count.places;
      // A repeated match can be the first occurrence inside the selected folder.
      const tree::NodeRef node(it->node);
      bool covered = false;
      if (it->repeated) {
        for (auto part = node; part != folder.folder();) {
          part = tree.parent(part);
          const auto* above = index.find(part);
          if (above && above->rule == it->rule) {
            covered = true;
            break;
          }
        }
      }
      if (!covered) count.allocated += tree.allocated(node);
    }
  }
  return counts;
}

}  // namespace maior::rules
