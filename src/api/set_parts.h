#pragma once

#include <vector>

#include "api/backend.h"
#include "tree/tree.h"

namespace maior::api {

// The members of the set that are in the tree of `scan`, each with its kept items there: the cuts
// that a set delete would make. The node ids of the view count when it is of this scan; else the
// paths are looked up in this tree.
[[nodiscard]] std::vector<tree::Cut> set_cuts(const SetView& view, const ReadyScan& scan);

}  // namespace maior::api
