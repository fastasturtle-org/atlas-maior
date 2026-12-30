#include "removal/protection.h"

#include <algorithm>

#include "util/path_root.h"

namespace maior::removal {
namespace {

// The data volume holds the same folders as the root under another path.
constexpr std::string_view kDataVolume = "/System/Volumes/Data";

std::string_view trimmed(std::string_view path) {
  while (path.size() > std::max<std::size_t>(root_size(path), 1) && path.ends_with('/')) {
    path.remove_suffix(1);
  }
  return path;
}

std::string_view parent_of(std::string_view path) {
  const auto slash = path.rfind('/');
  if (slash == std::string_view::npos) return {};
  // The parent of a top-level folder is the root, with its slash: "/" or "C:/".
  return slash + 1 == root_size(path) ? path.substr(0, slash + 1) : path.substr(0, slash);
}

std::optional<std::string_view> system_reason(std::string_view path, std::string_view home,
                                              bool owned_drive_folder = false) {
  if (is_root(path)) return "the disk root";
  if (!owned_drive_folder && is_root(parent_of(path))) return "a top-level folder of the disk";
  if (!home.empty()) {
    if (path == home) return "the home folder";
    if (home.starts_with(path) && home.size() > path.size() && home[path.size()] == '/') {
      return "a folder that holds the home folder";
    }
    if (path.starts_with(home) && path.substr(home.size()) == "/Library") {
      return "the Library folder of the home folder";
    }
  }
  return std::nullopt;
}

}  // namespace

bool plain_path(std::string_view path) {
  if (!starts_at_root(path)) return false;
  if (is_root(path)) return true;
  std::size_t start = root_size(path);
  while (start <= path.size()) {
    const std::size_t end = std::min(path.find('/', start), path.size());
    const std::string_view part = path.substr(start, end - start);
    if (part.empty() || part == "." || part == "..") return false;
    start = end + 1;
  }
  return true;
}

bool drive_child(std::string_view path, const Places& places) {
  return places.root.size() == 3 && is_root(places.root) && path.starts_with(places.root) &&
         path.size() > 3 && path.find('/', 3) == std::string_view::npos && plain_path(path);
}

std::optional<std::string_view> protected_reason(std::string_view path, const Places& places,
                                                 Ownership owner) {
  path = trimmed(path);
  if (!plain_path(path)) return "not a plain absolute path";
  if (path == trimmed(places.root)) return "the scanned folder";
  const std::string_view home = trimmed(places.home);
  const bool owned = owner == Ownership::verified && drive_child(path, places);
  if (auto reason = system_reason(path, home, owned)) return reason;
  if (path == kDataVolume) return "the data volume of the disk";
  if (path.starts_with(kDataVolume) && path.size() > kDataVolume.size() &&
      path[kDataVolume.size()] == '/') {
    if (auto reason = system_reason(path.substr(kDataVolume.size()), home)) return reason;
  }
  return std::nullopt;
}

}  // namespace maior::removal
