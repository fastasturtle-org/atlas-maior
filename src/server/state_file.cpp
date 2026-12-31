#include "server/state_file.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <system_error>
#include <thread>

#include "removal/protection.h"
#include "scan/os.h"
#include "util/path_root.h"
#include "util/utf8.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

std::unexpected<std::string> fail(const fs::path& path, std::string_view problem) {
  return std::unexpected(std::format("{}: {}", to_utf8_lossy(path.generic_string()), problem));
}

bool valid_home(std::string_view home) {
  return full_path(home) && removal::plain_path(home) && !is_root(home);
}

}  // namespace

std::optional<std::string> home_folder() {
  const char* home = std::getenv("HOME");
  if (home && valid_home(home)) return std::string(home);
  return os::home_directory();
}

bool preview_home_matches(std::string_view resolved) {
  if (!valid_home(resolved)) return false;
  const char* home = std::getenv("HOME");
  if constexpr (fs::path::preferred_separator == '\\') {
    // Explorer normally sets no HOME. A native spelling may only confirm the same profile.
    if (!home) return true;
    std::string path(home);
    std::ranges::replace(path, '\\', '/');
    return path == resolved;
  }
  return home && home == resolved;
}

std::optional<fs::path> state_file(std::string_view name) {
  const std::optional<std::string> dir = home_folder();
  if (!dir) return std::nullopt;
  return fs::path(*dir) / ".local" / "state" / "maior" / name;
}

std::expected<void, std::string> make_private_dirs(const fs::path& dir) {
  std::error_code error;
  fs::path partial;
  for (const fs::path& part : dir) {
    partial /= part;
    std::error_code ignored;
    if (fs::exists(fs::symlink_status(partial, ignored))) continue;
    if (fs::create_directory(partial, error)) {
      fs::permissions(partial, fs::perms::owner_all, fs::perm_options::replace, error);
    }
    if (error) return fail(partial, error.message());
  }
  const fs::file_status status = fs::symlink_status(dir, error);
  if (error) return fail(dir, error.message());
  if (!fs::is_directory(status)) return fail(dir, "not a directory");
  return {};
}

std::expected<Fd, std::string> lock_state_file(const fs::path& file,
                                               std::chrono::milliseconds wait) {
  using Clock = std::chrono::steady_clock;
  using namespace std::chrono_literals;
  const auto deadline = Clock::now() + wait;
  if (auto made = make_private_dirs(file.parent_path()); !made)
    return std::unexpected(made.error());
  fs::path path = file;
  path += ".lock";
  while (Clock::now() < deadline) {
    auto lock = os::lock_private_file(path, false);
    if (lock) return std::move(*lock);
    if (lock.error() != std::errc::operation_would_block) return fail(path, lock.error().message());
    std::this_thread::sleep_until(std::min(deadline, Clock::now() + 10ms));
  }
  return fail(path, "timed out waiting for another writer");
}

std::expected<void, std::string> write_state_file(const fs::path& file, std::string_view text) {
  if (auto made = make_private_dirs(file.parent_path()); !made) return made;
  if (const auto written = os::replace_file(file, text, 0600); !written) {
    return fail(file, written.error().message());
  }
  return {};
}

}  // namespace maior::server
