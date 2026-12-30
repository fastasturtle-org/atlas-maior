#include "rules/index.h"

#include <algorithm>

namespace maior::rules {

Index::Index(std::shared_ptr<const RuleSet> rules, std::vector<Match> matches,
             const tree::Tree& tree)
    : rules_(std::move(rules)), matches_(std::move(matches)), counts_(rules_->rules().size()) {
  std::ranges::sort(matches_, {}, &Match::node);
  for (const Match& match : matches_) {
    const tree::NodeRef node(match.node);
    RuleCount& count = counts_[match.rule];
    ++count.places;
    if (!match.repeated) count.allocated += tree.allocated(node);
  }
  places_ = matches_;
  std::ranges::sort(places_, [&](const Match& a, const Match& b) {
    const std::uint64_t left = tree.allocated(tree::NodeRef(a.node));
    const std::uint64_t right = tree.allocated(tree::NodeRef(b.node));
    if (left != right) return left > right;
    return a.node < b.node;
  });
}

const Match* Index::find(tree::NodeRef node) const {
  const auto found = std::ranges::lower_bound(matches_, node.value(), {}, &Match::node);
  if (found == matches_.end() || found->node != node.value()) return nullptr;
  return &*found;
}

std::size_t Index::memory_bytes() const {
  return matches_.capacity() * sizeof(Match) + places_.capacity() * sizeof(Match) +
         counts_.capacity() * sizeof(RuleCount);
}

}  // namespace maior::rules
