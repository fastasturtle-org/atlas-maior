#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace maior::removal {

// One line of the folders block of the set dialog: the places in this folder, or below it when
// `below` is set, that no deeper line counts.
struct SetFolder {
  std::string path;
  std::uint64_t places = 0;
  bool below = false;
};

inline constexpr std::size_t kSetDialogFolders = 8;

// The folders that hold the places, at most `limit` lines, most places first, then by path. Each
// place is counted in exactly one line. Past the limit the crowded branches are merged into a
// common folder, deepest first, and the lines with few places stay as they are.
[[nodiscard]] std::vector<SetFolder> group_folders(std::span<const std::string> places,
                                                   std::size_t limit = kSetDialogFolders);

// The path with the home folder shown as "~".
[[nodiscard]] std::string with_home(const std::string& path, const std::string& home);

}  // namespace maior::removal
