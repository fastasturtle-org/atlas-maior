#include "runner/paths.h"

#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <string>

namespace maior::runner {

Paths Paths::for_home(const std::filesystem::path& home) {
  return Paths{
      .apps_dir = home / "Applications",
      .launch_agents_dir = home / "Library" / "LaunchAgents",
      .state_dir = home / ".local" / "state" / "maior" / "runner",
  };
}

std::filesystem::path Paths::plist() const {
  return launch_agents_dir / (std::string(kBundleId) + ".plist");
}

std::expected<void, std::string> prepare_state_dir(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  std::error_code error;
  fs::create_directories(dir, error);
  if (!error && !fs::is_directory(fs::symlink_status(dir, error))) {
    error = std::make_error_code(std::errc::not_a_directory);
  }
  if (!error) fs::permissions(dir, fs::perms::owner_all, error);
  if (error) {
    return std::unexpected(
        std::format("cannot prepare the state directory {}: {}", dir.string(), error.message()));
  }
  // Not a range for: its ++ throws on an error.
  for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
    std::error_code ignored;
    if (!it->is_symlink(ignored) && it->is_regular_file(ignored)) {
      fs::permissions(it->path(), fs::perms::owner_read | fs::perms::owner_write,
                      fs::perm_options::replace | fs::perm_options::nofollow, ignored);
    }
  }
  return {};
}

std::optional<std::string> read_state_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(in), {});
}

std::optional<std::filesystem::path> home_dir() {
  const char* home = std::getenv("HOME");
  if (home == nullptr || *home == '\0') return std::nullopt;
  return std::filesystem::path(home);
}

}  // namespace maior::runner
