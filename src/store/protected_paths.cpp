#include "store/protected_paths.h"

#include <algorithm>
#include <array>

#include "scan/windows_rule_paths.h"
#include "util/fold.h"

namespace maior::store {
namespace {

// No complete official list exists (docs/onboarding-permissions-research.md). Each line is a
// place that the system guards by location or as private app data. A missing line leaves hashes
// that a process may test by guessing; an extra line only costs labels on the pale map.
constexpr std::array<std::string_view, 25> kInHome{
    "Desktop",
    "Documents",
    "Downloads",
    "Library/Mobile Documents",
    "Library/CloudStorage",
    "Library/Mail",
    "Library/Messages",
    "Library/Safari",
    "Library/Containers",
    "Library/Group Containers",
    "Library/Daemon Containers",
    "Library/Application Support/AddressBook",
    "Library/Application Support/CallHistoryDB",
    "Library/Application Support/CallHistoryTransactions",
    "Library/Application Support/com.apple.TCC",
    "Library/Application Support/Knowledge",
    "Library/Application Support/MobileSync",
    "Library/Calendars",
    "Library/Cookies",
    "Library/HomeKit",
    "Library/IdentityServices",
    "Library/Metadata/CoreSpotlight",
    "Library/Reminders",
    "Library/Suggestions",
    "Pictures/Photos Library.photoslibrary",
};

constexpr std::array<std::string_view, 3> kOnDisk{
    "/Library/Application Support/com.apple.TCC",
    "/Volumes",
    "/private/var/db",
};

// "/" reaches the home folder also through the data volume.
constexpr std::string_view kDataVolume = "/System/Volumes/Data";

}  // namespace

std::string path_key(std::string_view path) {
#if defined(__APPLE__)
  std::string key;
  fold_append(path, key);
  return key;
#elif defined(_WIN32)
  return os::windows_case_key(path);
#else
  return std::string(path);
#endif
}

std::vector<std::string> protected_folders(std::span<const std::string> homes) {
  std::vector<std::string> keys;
  const auto add = [&](const std::string& path) {
    for (auto key : {path_key(std::string(kDataVolume) + path), path_key(path)}) {
      if (std::ranges::find(keys, key) == keys.end()) keys.push_back(std::move(key));
    }
  };
  for (const auto& home : homes) {
    if (home.empty() || home == "/") continue;
    for (const auto part : kInHome) add(home + "/" + std::string(part));
  }
  for (const auto path : kOnDisk) add(std::string(path));
  return keys;
}

}  // namespace maior::store
