#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "scan/os.h"

namespace maior {

// The walk looks up a crossing by parent identity and name. Interactive additions
// also require the original path and mount identities on a later rescan.
struct CrossPoint {
  std::filesystem::path path;
  std::string name;
  std::int32_t parent_dev = 0;
  std::uint64_t parent_id = 0;
  std::int32_t dev = 0;  // of the file system mounted there
  std::uint64_t root_id = 0;
  // Interactive additions stay bound to the mount seen when the user selected it.
  bool pinned = false;
  std::uint64_t mount_id = 0;
  std::uint64_t parent_mount_id = 0;

  [[nodiscard]] bool parent_in_place() const;
};

// Open every component of an absolute POSIX directory without following replacement links.
[[nodiscard]] std::expected<os::Dir, std::error_code> open_directory_chain(
    const std::filesystem::path& path);

struct CrossPlan {
  std::vector<CrossPoint> points;
  std::vector<std::int32_t> devices;  // of the points
  std::vector<std::string> warnings;  // one line for each path that is not used

  [[nodiscard]] bool allows(std::int32_t dev) const;
  [[nodiscard]] const CrossPoint* find(std::string_view name, std::int32_t parent_dev,
                                       std::uint64_t parent_id) const;
};

// The absolute normal form of a --cross path: a relative path is below the root. No trailing
// separator. Reads nothing from the disk.
[[nodiscard]] std::filesystem::path cross_target(const std::filesystem::path& root,
                                                 std::string_view given);

// Strictly below the root, as text.
[[nodiscard]] bool strictly_inside(const std::filesystem::path& root,
                                   const std::filesystem::path& path);

enum class CrossCheck { mount_point, not_dir, not_mount_point };

// The entry as the folder that holds it lists it: a mount point is a folder that the walk does not
// enter (the same test as the walk).
[[nodiscard]] CrossCheck check_cross_entry(const os::Entry& entry, std::int32_t parent_dev);

// "--cross <path>", with the path quoted for a POSIX shell when it needs it.
[[nodiscard]] std::string cross_option(std::string_view path);

// "not scanned (other file systems): <path>; add --cross <path> to scan it"
[[nodiscard]] std::string not_entered_line(std::string_view path);

// Checks each path on the disk. A path that is not a mount point inside the root gives a warning
// and is not used.
[[nodiscard]] CrossPlan plan_crossings(const std::filesystem::path& root,
                                       std::span<const std::string> paths);

}  // namespace maior
