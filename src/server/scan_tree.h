#pragma once

#include <memory_resource>
#include <span>
#include <string>
#include <vector>

#include "scan/scan.h"
#include "tree/tree.h"

namespace maior::server {

// Needs a file-mode scan. Takes the scan apart while it builds, to keep the peak memory down.
// File times after time_limit do not count for the time of their directories.
[[nodiscard]] tree::Tree tree_from_scan(
    ScanResult scan, std::pmr::memory_resource* memory = std::pmr::get_default_resource(),
    UnixTime time_limit = kNoTime);

// The nodes of these paths, sorted; a path that is not in the tree is left out.
[[nodiscard]] std::vector<tree::NodeRef> nodes_of(const tree::Tree& tree,
                                                  std::span<const std::string> paths);

}  // namespace maior::server
