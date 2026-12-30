#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "query/age.h"
#include "query/groups.h"
#include "tree/tree.h"

namespace maior::query {

struct GroupTotals {
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint64_t files = 0;
};

// By group id.
using Breakdown = std::array<GroupTotals, kGroupCount>;

// By AgeScale::slot: the classes from young to old, then unknown.
using AgeBreakdown = std::array<GroupTotals, kAgeClassCount + 1>;

// The group of each node by node id; kNoGroup for a directory.
[[nodiscard]] std::vector<std::int8_t> file_groups(const tree::Tree& tree);

// The files of the subtree of `node`, summed by group. `groups` comes from file_groups.
[[nodiscard]] Breakdown breakdown(const tree::Tree& tree, tree::NodeRef node,
                                  std::span<const std::int8_t> groups);

// The subtree of `node` by the age class of each node to `reference`. A directory's own size
// counts in its class, so the allocated sizes sum to the node's.
[[nodiscard]] AgeBreakdown age_breakdown(const tree::Tree& tree, tree::NodeRef node,
                                         UnixTime reference);

}  // namespace maior::query
