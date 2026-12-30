#pragma once

#include <cstddef>
#include <span>
#include <string>

#include "rules/entities.h"
#include "tree/tree.h"

namespace maior::rules {

// A probe reads at most this much of the start of its file.
inline constexpr std::size_t kProbeHead = 4096;

// The reads of the probes on disk. A file is read only when the place and the file are on the file
// system of the scan root, and no folder on the way is one that the scan did not enter
// (`not_entered`, sorted): the place is opened from the scan root one folder at a time, each part
// with O_NOFOLLOW, as delete finds its target. The existence of a path is checked from the home
// folder one part at a time with lstat: a link or another file system on the way gives "unknown".
// The tree and `not_entered` must outlive the result.
[[nodiscard]] ProbeIo disk_probe_io(const tree::Tree& tree, std::string home,
                                    std::span<const tree::NodeRef> not_entered = {});

}  // namespace maior::rules
