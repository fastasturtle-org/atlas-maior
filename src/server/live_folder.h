#pragma once

#include <cstdint>
#include <expected>

#include "api/backend.h"
#include "server/live_tracker.h"

namespace maior::server {

// The most files and folders that one inner map builds a tree of; a larger folder stays flat.
inline constexpr std::uint64_t kMaxFolderEntries = 200'000;

// The inner map of a tracked folder that reads as done, from the records of the running walk, by
// the rules of the treemap (rects of 3 px and more, at most 4,000). not_read when the folder is
// not done or the walk has closed its records; too_large past kMaxFolderEntries.
[[nodiscard]] std::expected<api::FolderMap, api::FolderRefusal> folder_map(
    const LiveTracker& tracker, std::uint32_t track, double width, double height);

}  // namespace maior::server
