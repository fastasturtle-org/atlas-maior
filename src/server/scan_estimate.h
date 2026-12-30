#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "api/backend.h"
#include "scan/os.h"

namespace maior::server {

// The counts of the last finished scan of one root, kept between server starts.
struct SavedScan {
  std::string root;
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t allocated = 0;
  std::uint64_t finished_unix_ms = 0;

  bool operator==(const SavedScan&) const = default;
};

inline constexpr std::size_t kMaxSavedScans = 50;

// <home_folder()>/.local/state/maior/scans.json; nullopt without a home directory.
[[nodiscard]] std::optional<std::filesystem::path> default_saved_scans_file();

// Newest first. Empty when the file is missing, broken, a link, or open to other users.
[[nodiscard]] std::vector<SavedScan> load_saved_scans(const std::filesystem::path& file);

// Puts the scan first in place of an older one of the same root and keeps the newest
// kMaxSavedScans. Makes the directory with mode 0700 and the file with 0600; an untrusted file is
// replaced.
[[nodiscard]] std::expected<void, std::string> save_scan(const std::filesystem::path& file,
                                                         const SavedScan& scan);

using NodeProbe = std::function<std::optional<os::VolumeNodes>(const std::string&)>;

[[nodiscard]] std::optional<os::VolumeNodes> volume_nodes_of(const std::string& path);

// The macOS system volume holds only the system; the rest of "/" is on this volume.
inline constexpr std::string_view kDataVolume = "/System/Volumes/Data";

// The last scan of the root, else the used file nodes when the root is the root of a volume
// ("/" adds the data volume), else none.
[[nodiscard]] std::optional<api::ExpectedItems> expected_items(const std::string& root,
                                                               const std::optional<SavedScan>& last,
                                                               const NodeProbe& probe);

// Where the estimate of a scan comes from. Both empty: no estimate, and nothing is saved.
struct EstimateSources {
  std::optional<std::filesystem::path> saved_scans;
  NodeProbe nodes;
};

}  // namespace maior::server
