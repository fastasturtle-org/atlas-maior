#pragma once

#include <sys/stat.h>

#include "scan/os.h"

namespace maior::os {

[[nodiscard]] inline std::error_code errno_code(int value) {
  return {value, std::generic_category()};
}

[[nodiscard]] constexpr Kind kind_of_mode(mode_t mode) {
  switch (mode & S_IFMT) {
    case S_IFREG:
      return Kind::file;
    case S_IFDIR:
      return Kind::dir;
    case S_IFLNK:
      return Kind::symlink;
    default:
      return Kind::other;
  }
}

}  // namespace maior::os
