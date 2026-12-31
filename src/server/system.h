#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

#include "server/service.h"

namespace maior::server {

[[nodiscard]] std::vector<api::ReadError> read_error_sample(std::span<const ScanError> errors);

// A file-mode scan of the disk, made into a tree.
// The mount points in cross are entered (plan_crossings, again at each scan).
[[nodiscard]] ScanFunction disk_scanner(std::optional<std::size_t> threads,
                                        std::vector<std::string> cross = {},
                                        ScanReader first = ScanReader::walk);

// Total and free bytes of the volume that holds the path.
[[nodiscard]] std::optional<api::Volume> volume_of(const std::string& path);

// `open -R <path>`: shows the path in Finder.
[[nodiscard]] bool reveal_in_finder(const std::string& path);

// `open <url>`: the default browser.
[[nodiscard]] bool open_in_browser(const std::string& url, std::stop_token stop = {});

}  // namespace maior::server
