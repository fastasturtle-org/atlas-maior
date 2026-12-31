#pragma once

#include <cstdint>
#include <string_view>

namespace maior::removal {

enum class MountCheck { same, boundary, unknown };

// For both listed entries and opened directories. A bind mount can preserve the device and inode.
// Either the kernel's mount-root flag or two mount IDs can establish that a step is safe.
[[nodiscard]] constexpr MountCheck check_mount(std::int32_t dev, std::uint64_t mount_id,
                                               const auto& child) {
  if (child.dev != dev || child.mount_point) return MountCheck::boundary;
  if (mount_id && child.mount_id)
    return mount_id == child.mount_id ? MountCheck::same : MountCheck::boundary;
  return child.mount_known ? MountCheck::same : MountCheck::unknown;
}

inline constexpr std::string_view kUnknownMount =
    "cannot verify the mount boundary; use a Linux host with statx mount support (5.8 or later)";

}  // namespace maior::removal
