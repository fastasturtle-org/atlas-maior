#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace maior::removal {

struct Places {
  std::string root;  // the scan root
  std::string home;  // empty: not known
};

// Why the item at an absolute path may not be removed itself, or nullopt: the disk root, a
// top-level folder, the scan root, the home folder, a folder that holds it, ~/Library. Items inside
// a protected folder may be removed. Pure: the checks on disk (mount points, other spellings of the
// same folder) are in target.h. Absolute, and no empty, "." or ".." part: the only spelling a tree
// path has.
[[nodiscard]] bool plain_path(std::string_view path);

[[nodiscard]] bool drive_child(std::string_view path, const Places& places);

enum class Ownership { unknown, verified };
[[nodiscard]] std::optional<std::string_view> protected_reason(
    std::string_view path, const Places& places, Ownership owner = Ownership::unknown);

}  // namespace maior::removal
