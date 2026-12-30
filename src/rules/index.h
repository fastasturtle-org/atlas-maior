#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "rules/rule_set.h"
#include "tree/tree.h"

namespace maior::rules {

struct Match {
  std::uint32_t node = 0;
  std::uint16_t rule = 0;  // index in the rule set
  bool repeated = false;   // the same rule matched an ancestor
};
static_assert(sizeof(Match) == 8);

struct RuleCount {
  std::uint64_t places = 0;
  std::uint64_t allocated = 0;  // matches not under a match of the same rule
};

// The result of one match of one tree: immutable, shared by readers.
class Index {
 public:
  Index(std::shared_ptr<const RuleSet> rules, std::vector<Match> matches, const tree::Tree& tree);

  [[nodiscard]] const RuleSet& rules() const { return *rules_; }
  [[nodiscard]] const std::shared_ptr<const RuleSet>& rule_set() const { return rules_; }
  [[nodiscard]] std::span<const Match> matches() const { return matches_; }
  [[nodiscard]] const Match* find(tree::NodeRef node) const;
  // Every match, largest first, including matches nested in another place.
  [[nodiscard]] std::span<const Match> places() const { return places_; }
  [[nodiscard]] std::span<const RuleCount> counts() const { return counts_; }
  [[nodiscard]] std::size_t memory_bytes() const;

 private:
  std::shared_ptr<const RuleSet> rules_;
  std::vector<Match> matches_;  // by node
  std::vector<Match> places_;
  std::vector<RuleCount> counts_;
};

}  // namespace maior::rules
