#include "server/last_scan.h"

#include <algorithm>
#include <charconv>
#include <format>

#include "scan/os.h"
#include "server/rule_files.h"
#include "server/state_file.h"
#include "store/protected_paths.h"

namespace maior::server {
namespace {

constexpr std::uint64_t kMaxAgeMs = 30ULL * 24 * 60 * 60 * 1000;

// FNV-1a of each part and a NUL after it, so "ab", "c" and "a", "bc" differ.
void mix(std::uint64_t& hash, std::string_view value) {
  const auto step = [&](unsigned char byte) { hash = (hash ^ byte) * 1099511628211ULL; };
  for (const char c : value) step(static_cast<unsigned char>(c));
  step(0);
}

// "<key>.shape.<pid>.tmp" of a process that is gone.
bool broken_save(std::string_view name) {
  constexpr std::string_view kMiddle = ".shape.";
  constexpr std::string_view kEnd = ".tmp";
  const auto middle = name.find(kMiddle);
  if (middle == std::string_view::npos || !name.ends_with(kEnd)) return false;
  const auto digits =
      name.substr(middle + kMiddle.size(), name.size() - middle - kMiddle.size() - kEnd.size());
  int pid = 0;
  const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), pid);
  if (error != std::errc() || end != digits.data() + digits.size() || pid <= 0) return false;
  return pid != os::process_id() && !os::process_alive(pid);
}

// $HOME as set and canonical, and the home of the account as given and canonical: a link or
// another letter case must not move a protected folder out of the list.
std::vector<std::string> home_spellings(const std::string& home) {
  std::vector<std::string> homes{home};
  if (auto account = os::home_directory()) homes.push_back(*account);
  for (std::size_t i = 0, n = homes.size(); i < n; ++i) {
    std::error_code error;
    const auto canonical = std::filesystem::weakly_canonical(homes[i], error);
    if (!error) homes.push_back(canonical.generic_string());
  }
  return homes;
}

}  // namespace

std::uint64_t last_scan_key(std::string_view root, std::span<const std::string> cross,
                            bool from_runner) {
  std::uint64_t hash = 14695981039346656037ULL;
  mix(hash, from_runner ? "runner" : "serve");
  mix(hash, root);
  for (const auto& mount : cross) mix(hash, mount);
  return hash;
}

std::optional<CacheOptions> last_scan_options(std::string_view root,
                                              std::span<const std::string> cross, bool no_cache,
                                              bool from_runner,
                                              const std::optional<RulePaths>& paths) {
  if (!paths || !preview_home_matches(paths->home)) return std::nullopt;
  const auto key = last_scan_key(root, cross, from_runner);
  const auto dir = std::filesystem::path(paths->home) / ".cache" / "maior" / "last-scan";
  CacheOptions options{.file = dir / std::format("{:016x}.shape", key),
                       .key = key,
                       .protected_folders = store::protected_folders(home_spellings(paths->home)),
                       .enabled = false};
  if (!no_cache) {
    const auto settings = read_settings_file(paths->settings_file);
    options.enabled = !settings.error && settings.settings.last_scan;
  }
  return options;
}

bool remove_old_files(const std::filesystem::path& dir) {
  return os::remove_private_files(dir, [](std::string_view name) {
    const bool tree =
        name.ends_with(".dtree") || (name.contains(".dtree.") && name.ends_with(".tmp"));
    return tree || broken_save(name);
  });
}

std::optional<store::Shape> LastScan::open(std::uint64_t now_ms) noexcept try {
  if (!options_) return std::nullopt;
  (void)remove_old_files(options_->file.parent_path());
  if (!options_->enabled) return std::nullopt;
  auto shape = store::load(options_->file, options_->key);
  if (!shape) return std::nullopt;
  saved_ = true;
  const auto time = shape->finished_unix_ms;
  if (time > now_ms || now_ms - time > kMaxAgeMs) return std::nullopt;
  return shape;
} catch (...) {
  // A cleanup or a read that fails only leaves the shape off; the server starts all the same.
  return std::nullopt;
}

void LastScan::save(std::uint64_t scan_id, const tree::Tree& tree,
                    std::uint64_t finished_unix_ms) noexcept {
  if (!options_ || !options_->enabled) return;
  try {
    const auto shape = store::make_shape(tree, options_->key, store::new_salt(), finished_unix_ms,
                                         options_->protected_folders);
    const std::lock_guard lock(mutex_);
    if (scan_id <= forgotten_) return;
    if (make_private_dirs(options_->file.parent_path()) && store::save(options_->file, shape)) {
      saved_ = true;
    }
  } catch (const std::exception&) {
    // No shape at the next start must not fail the current scan.
  }
}

bool LastScan::forget(std::uint64_t through) {
  if (!options_) return true;
  const std::lock_guard lock(mutex_);
  forgotten_ = std::max(forgotten_, through);
  const bool removed = os::forget_private_file(options_->file);
  if (removed) saved_ = false;
  return removed;
}

}  // namespace maior::server
