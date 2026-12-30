#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "tree/tree.h"

namespace maior::query {

struct Group {
  int id = 0;
  std::string_view name;
};

inline constexpr std::size_t kGroupCount = 12;
inline constexpr int kOtherGroup = 0;
inline constexpr int kNoGroup = -1;

[[nodiscard]] std::span<const Group> groups();

// By extension, case-insensitive. A name without an extension goes by the exact name or by the
// name of its directory. kOtherGroup when nothing matches.
[[nodiscard]] int group_of(std::string_view file_name, std::string_view parent_name = {});

// The colour key of the treemap: the group of a file, kNoGroup for a directory.
[[nodiscard]] int file_type_key(const tree::Tree& tree, tree::NodeRef node);

}  // namespace maior::query
