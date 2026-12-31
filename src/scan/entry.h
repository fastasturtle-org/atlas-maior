#pragma once

#include <cstdint>
#include <string_view>
#include <system_error>

#include "util/unix_time.h"

namespace maior::os {

enum class Kind : std::uint8_t { file, dir, symlink, other };

// An exact shared data stream. A zero id means the OS supplied no proof of full sharing.
struct Clone {
  std::uint64_t id = 0;
  std::uint64_t bytes = 0;
  std::int32_t volume = 0;
  std::uint32_t refs = 0;
  bool operator==(const Clone&) const = default;
};

struct Entry {
  std::string_view name;
  Kind kind = Kind::other;
  std::int32_t dev = 0;
  std::uint64_t file_id = 0;
  std::uint32_t link_count = 1;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  bool mount_point = false;
  bool mount_known = true;     // Linux statx can omit the mount-root attribute
  std::uint64_t mount_id = 0;  // 0 when unavailable

  Clone clone{};
  [[nodiscard]] bool deferred_size() const { return link_count > 1 || clone.id != 0; }

  bool operator==(const Entry&) const = default;
};

struct EntryError {
  std::string_view name;  // empty if the kernel gave no name
  std::error_code error;
};

}  // namespace maior::os
