#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "tree/tree.h"

namespace maior::layout {

struct NamedTree {
  std::string name;
  std::function<tree::Tree()> make;
};

// Shapes and values that a compact layout gets wrong first: no node, one node, a very wide
// folder, a very deep chain, sizes at and above 2^32 units and not a multiple of any block,
// times 0, unknown, far in the future, created after modified, names empty, 255 bytes, not UTF-8,
// the same in many folders.
[[nodiscard]] tree::Tree one_node();
[[nodiscard]] tree::Tree wide_folder(std::uint32_t files);
[[nodiscard]] tree::Tree deep_chain(std::uint32_t depth);
[[nodiscard]] tree::Tree odd_sizes();
[[nodiscard]] tree::Tree odd_times();
[[nodiscard]] tree::Tree odd_names();
// All of the above mixed at random, the same for each seed.
[[nodiscard]] tree::Tree mixed_tree(std::uint32_t seed, std::uint32_t nodes);

// The trees of the property tests at the given scale (1: the ctest sizes).
[[nodiscard]] std::vector<NamedTree> edge_trees(std::uint32_t scale = 1);

}  // namespace maior::layout
