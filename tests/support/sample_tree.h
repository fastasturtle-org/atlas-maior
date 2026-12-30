#pragma once

#include <cstdint>
#include <string_view>

#include "tree/tree.h"

namespace maior::test {

// /r                                           times (created, own modified)
//   a/          x (100, 90), y (300, 250), empty/   a 10 500, x 20 100, y 30 300, empty 40 700
//   b/          w (1000, 1)                      b 50 60, w 70 80
//   z (50, 50)                                   z unknown; root 1 2
[[nodiscard]] tree::Tree sample_tree();

// Directories and files with random sizes, the same for each seed.
[[nodiscard]] tree::Tree random_tree(std::uint32_t seed, std::uint32_t nodes);

[[nodiscard]] tree::NodeRef find_child(const tree::Tree& tree, tree::NodeRef parent,
                                       std::string_view name);

}  // namespace maior::test
