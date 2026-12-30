#pragma once

#include <cstdint>

namespace maior::os {

struct FileIdentity {
  std::int32_t dev = 0;
  std::uint64_t file_id = 0;

  bool operator==(const FileIdentity&) const = default;
};

}  // namespace maior::os
