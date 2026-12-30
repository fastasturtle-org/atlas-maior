#pragma once

#include <cstddef>
#include <string_view>

namespace maior {

// The length of the root at the start of a path: 1 for "/", 0 when the path is not absolute. The
// tree keeps '/' between the parts of a path: "/Users/x" on macOS and Linux; on Windows
// "C:/Users/x" (a drive, root "C:/"), and "/x" for the root of the current drive. The only system
// test outside the OS files: rules, api and removal use it, and they do not link the OS layer.
[[nodiscard]] constexpr std::size_t root_size(std::string_view path) {
#if defined(_WIN32)
  const auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
  if (path.size() >= 3 && letter(path[0]) && path[1] == ':' && path[2] == '/') return 3;
#endif
  return path.starts_with('/') ? 1 : 0;
}

// Does the path start at a root, so that it is absolute?
[[nodiscard]] constexpr bool starts_at_root(std::string_view path) { return root_size(path) > 0; }

// Does the path name its place without a current drive: "/x" on macOS and Linux, "C:/x" on
// Windows. Git Bash sets HOME to "/c/Users/x", which Windows reads as a folder "c" on the
// current drive.
[[nodiscard]] constexpr bool full_path(std::string_view path) {
#if defined(_WIN32)
  return root_size(path) == 3;
#else
  return root_size(path) == 1;
#endif
}

// Is the path a root and nothing else ("/", or "C:/" on Windows)?
[[nodiscard]] constexpr bool is_root(std::string_view path) {
  return !path.empty() && root_size(path) == path.size();
}

}  // namespace maior
