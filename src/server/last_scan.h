#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "server/rule_files.h"
#include "store/shape.h"
#include "tree/tree.h"

namespace maior::server {

struct CacheOptions {
  std::filesystem::path file;  // <home>/.cache/maior/last-scan/<key>.shape
  std::uint64_t key = 0;
  std::vector<std::string> protected_folders;
  bool enabled = true;
  std::function<void(const std::string&)> log;  // one line of the guided pass
};

// The root, the --cross scope and the runner each give their own shape.
[[nodiscard]] std::uint64_t last_scan_key(std::string_view root, std::span<const std::string> cross,
                                          bool from_runner);
[[nodiscard]] std::optional<CacheOptions> last_scan_options(
    std::string_view root, std::span<const std::string> cross, bool no_cache, bool from_runner,
    const std::optional<RulePaths>& paths = default_rule_paths());

// Files of the full-tree format of 2026-12-12 and temporary files of a save that broke off.
[[nodiscard]] bool remove_old_files(const std::filesystem::path& dir);

// The scan thread saves; forget can come on any request thread.
class LastScan {
 public:
  explicit LastScan(std::optional<CacheOptions> options) : options_(std::move(options)) {}
  // Removes old files, then reads a valid shape at most 30 days old.
  [[nodiscard]] std::optional<store::Shape> open(std::uint64_t now_ms) noexcept;
  void save(std::uint64_t scan_id, const tree::Tree& tree, std::uint64_t finished_unix_ms) noexcept;
  // Scans up to `through` never save again.
  [[nodiscard]] bool forget(std::uint64_t through);
  // A shape file of this key was read or written and not forgotten since.
  [[nodiscard]] bool saved() const { return saved_.load(std::memory_order_relaxed); }
  void log(const std::string& line) const {
    if (options_ && options_->log) options_->log(line);
  }

 private:
  const std::optional<CacheOptions> options_;
  std::mutex mutex_;
  std::uint64_t forgotten_ = 0;
  std::atomic<bool> saved_ = false;
};

}  // namespace maior::server
