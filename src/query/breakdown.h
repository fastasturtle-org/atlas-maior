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

struct Breakdown {
  std::array<GroupTotals, kGroupCount> groups;
  std::array<GroupTotals, kAgeClassCount + 1> ages;  // youngest first, unknown last
};

// The group of each node by node id; kNoGroup for a directory.
[[nodiscard]] std::vector<std::int8_t> file_groups(const tree::Tree& tree);

// Files count by type and age. A directory's own bytes count only by age.
// `groups` comes from file_groups for the same tree.
[[nodiscard]] Breakdown breakdown(const tree::Tree& tree, tree::NodeRef node,
                                  std::span<const std::int8_t> groups, UnixTime reference);

}  // namespace maior::query
