#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#include "scan/scan.h"

namespace maior::test {

// The id of the directory at the path: one path per directory, so only for small trees.
[[nodiscard]] inline std::optional<std::uint32_t> find_dir(const ScanResult& result,
                                                           const std::filesystem::path& path) {
  for (std::uint32_t id = 0; id < result.dirs.size(); ++id) {
    if (result.dir_path(id) == path) return id;
  }
  return std::nullopt;
}

}  // namespace maior::test
