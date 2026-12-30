#pragma once

#include <string>

#include "tree/tree.h"

namespace maior::layout {

// What a compact layout can use in a tree: totals and histograms only, no names.
[[nodiscard]] std::string tree_stats(const tree::Tree& tree);

}  // namespace maior::layout
