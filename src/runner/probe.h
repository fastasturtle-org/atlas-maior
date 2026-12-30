#pragma once

#include <filesystem>
#include <string_view>

namespace maior::runner {

// TCC's own directory: listable only with Full Disk Access, which makes it a cheap test.
inline constexpr std::string_view kProtectedDir = "Library/Application Support/com.apple.TCC";

// Booleans only: nothing from inside the protected directory ever reaches a result file.
struct Access {
  std::filesystem::path protected_dir;
  bool runner_can_list = false;
  bool child_du_can_read = false;

  [[nodiscard]] bool present() const { return runner_can_list; }
};

[[nodiscard]] std::filesystem::path protected_dir(const std::filesystem::path& home);

// The du child tells whether the grant carries over to the tools the benchmark spawns.
[[nodiscard]] Access check_access(const std::filesystem::path& dir);

}  // namespace maior::runner
