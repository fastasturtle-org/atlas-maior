#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "scan/os.h"
#include "store/shape.h"

namespace maior::server {

// Limit the work that competes with the first scan.
struct GuidedBudget {
  std::chrono::milliseconds time{100};
  std::size_t folders = 2000;
  std::size_t entries = 100'000;
  std::size_t per_folder = 20'000;
};

struct GuidedNames {
  std::vector<std::string> names;  // by block index; "" where none was found
  std::size_t folders = 0;         // listed
  std::size_t entries = 0;         // read
};

// The names of the blocks of the shape that are still on disk. Lists the root, then only folders
// of the shape that have a block with a hash below them, largest first. Each folder is opened
// relative to its parent without following a link, and only on the device of the root. The time
// and the stop are checked after each name; one slow call of the system can still go past them.
[[nodiscard]] GuidedNames guided_names(const std::string& root, const store::Shape& shape,
                                       const GuidedBudget& budget = {}, std::stop_token stop = {});

// A folder is entered only on the device of its parent; nullopt: its device is not known.
[[nodiscard]] bool same_device(std::int32_t parent, std::optional<std::int32_t> child);

}  // namespace maior::server
