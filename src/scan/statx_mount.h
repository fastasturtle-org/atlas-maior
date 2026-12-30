#pragma once

#include <cstdint>
#include <optional>

namespace maior::os {

// STATX_ATTR_MOUNT_ROOT of the Linux UAPI.
inline constexpr std::uint64_t kStatxAttrMountRoot = 0x2000;

// Whether statx says the entry is a mount root. nullopt when its attributes_mask does not have
// the bit (Linux before 5.8): the kernel does not say, and only a change of device shows a mount.
[[nodiscard]] constexpr std::optional<bool> statx_mount_root(std::uint64_t attributes_mask,
                                                             std::uint64_t attributes) {
  if ((attributes_mask & kStatxAttrMountRoot) == 0) return std::nullopt;
  return (attributes & kStatxAttrMountRoot) != 0;
}

}  // namespace maior::os
