#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "rules/index.h"
#include "tree/tree.h"

namespace maior::rules {

// A folder and everything inside it. In breadth-first order a subtree is one run of node ids per
// level, so a test is a binary search over its depth.
class Subtree {
 public:
  Subtree(const tree::Tree& tree, tree::NodeRef folder);

  [[nodiscard]] tree::NodeRef folder() const { return folder_; }
  [[nodiscard]] bool whole() const { return folder_ == tree::kRoot; }
  [[nodiscard]] bool contains(tree::NodeRef node) const;
  // The runs [first, end), ascending.
  [[nodiscard]] const std::vector<std::pair<std::uint32_t, std::uint32_t>>& runs() const {
    return runs_;
  }

 private:
  tree::NodeRef folder_;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> runs_;
};

// Per rule of the index, the matches at and inside the folder, counted as Index::counts counts
// the whole tree. Reads only the matches inside the folder.
[[nodiscard]] std::vector<RuleCount> counts_in(const Index& index, const tree::Tree& tree,
                                               const Subtree& folder);

}  // namespace maior::rules
