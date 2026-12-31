#include "scan/cross.h"

#include <algorithm>
#include <format>
#include <system_error>

#include "scan/os.h"
#include "scan/walk.h"
#include "util/utf8.h"

namespace maior {

namespace fs = std::filesystem;

std::expected<os::Dir, std::error_code> open_directory_chain(const fs::path& path) {
#if defined(_WIN32)
  (void)path;
  return std::unexpected(std::make_error_code(std::errc::not_supported));
#else
  if (!path.is_absolute() || path.native().contains('\0'))
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  auto dir = os::Dir::open("/");
  for (const auto& part : path.relative_path()) {
    if (!dir) return dir;
    if (part.empty() || part == "." || part == "..")
      return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    dir = dir->open_at(part.c_str());
  }
  return dir;
#endif
}

bool CrossPoint::parent_in_place() const {
  const auto parent = open_directory_chain(path.parent_path());
  if (!parent) return false;
  const auto info = parent->info();
  return info && info->dev == parent_dev && info->file_id == parent_id &&
         (!parent_mount_id || info->mount_id == parent_mount_id);
}

bool CrossPlan::allows(std::int32_t dev) const { return std::ranges::contains(devices, dev); }

const CrossPoint* CrossPlan::find(std::string_view name, std::int32_t parent_dev,
                                  std::uint64_t parent_id) const {
  for (const CrossPoint& point : points) {
    if (point.name == name && point.parent_dev == parent_dev && point.parent_id == parent_id) {
      return &point;
    }
  }
  return nullptr;
}

fs::path cross_target(const fs::path& root, std::string_view given) {
  const fs::path path(given);
  fs::path joined = (path.is_absolute() ? path : root / path).lexically_normal();
  if (joined.has_relative_path() && !joined.has_filename()) joined = joined.parent_path();
  return joined;
}

bool strictly_inside(const fs::path& root, const fs::path& path) {
  const fs::path relative = path.lexically_relative(root);
  if (relative.empty() || relative == ".") return false;
  return *relative.begin() != "..";
}

CrossCheck check_cross_entry(const os::Entry& entry, std::int32_t parent_dev) {
  if (entry.kind != os::Kind::dir) return CrossCheck::not_dir;
  return same_volume(entry, parent_dev) ? CrossCheck::not_mount_point : CrossCheck::mount_point;
}

std::string cross_option(std::string_view path) {
  const bool plain = !path.empty() && std::ranges::all_of(path, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           std::string_view("/._-+,:@%=").contains(c);
  });
  if (plain) return std::format("--cross {}", path);
  std::string quoted = "'";
  for (const char c : path) {
    if (c == '\'') {
      quoted += "'\\''";
    } else {
      quoted += c;
    }
  }
  return std::format("--cross {}'", quoted);
}

std::string not_entered_line(std::string_view path) {
  const std::string shown = to_utf8_lossy(path);
  return std::format("not scanned (other file systems): {}; add {} to scan it", shown,
                     cross_option(shown));
}

namespace {

// The entry of exactly this name in the folder.
std::optional<os::Entry> listed(const os::Dir& dir, std::string_view name) {
  os::EntryBuffer buffer(16 * 1024);
  std::optional<os::Entry> found;
  (void)dir.read_entries(buffer, [&](const std::expected<os::Entry, os::EntryError>& entry) {
    if (entry && !found && entry->name == name) {
      found = *entry;
      found->name = {};
    }
  });
  return found;
}

std::expected<CrossPoint, std::string> check_point(const fs::path& root, std::string_view given) {
  std::error_code error;
  const fs::path path = fs::weakly_canonical(cross_target(root, given), error);
  if (error) return std::unexpected(std::format("cannot be read: {}", error.message()));
  if (!strictly_inside(root, path)) {
    return std::unexpected(
        std::format("not inside the scanned folder {}", to_utf8_lossy(root.generic_string())));
  }
  auto parent = os::Dir::open(path.parent_path());
  if (!parent) {
    return std::unexpected(
        std::format("the folder that holds it cannot be read: {}", parent.error().message()));
  }
  const auto parent_info = parent->info();
  if (!parent_info) {
    return std::unexpected(
        std::format("the folder that holds it cannot be read: {}", parent_info.error().message()));
  }
  const std::string name = path.filename().string();
  const auto entry = listed(*parent, name);
  if (!entry) return std::unexpected("no such folder");
  switch (check_cross_entry(*entry, parent_info->dev)) {
    case CrossCheck::not_dir:
      return std::unexpected("not a folder");
    case CrossCheck::not_mount_point:
      return std::unexpected("not a mount point; the scan enters it without --cross");
    case CrossCheck::mount_point:
      break;
  }
  const auto mounted = parent->open_at(name.c_str());
  if (!mounted)
    return std::unexpected(std::format("cannot be read: {}", mounted.error().message()));
  const auto info = mounted->info();
  if (!info) return std::unexpected(std::format("cannot be read: {}", info.error().message()));
  return CrossPoint{.path = path,
                    .name = name,
                    .parent_dev = parent_info->dev,
                    .parent_id = parent_info->file_id,
                    .dev = info->dev,
                    .root_id = info->file_id};
}

}  // namespace

CrossPlan plan_crossings(const fs::path& root, std::span<const std::string> paths) {
  CrossPlan plan;
  if (paths.empty()) return plan;
  std::error_code error;
  fs::path base = fs::absolute(root, error);
  if (!error) {
    fs::path canonical = fs::weakly_canonical(base, error);
    if (!error) base = std::move(canonical);
  }
  std::vector<CrossPoint> found;
  for (const std::string& given : paths) {
    auto point = check_point(base, given);
    if (!point) {
      plan.warnings.push_back(
          std::format("--cross {}: {}; not used", to_utf8_lossy(given), point.error()));
      continue;
    }
    const bool twice = std::ranges::any_of(found, [&](const CrossPoint& other) {
      return other.parent_dev == point->parent_dev && other.parent_id == point->parent_id &&
             other.name == point->name;
    });
    if (!twice) found.push_back(std::move(*point));
  }
  // A point inside a file system that the scan does not enter is never met.
  std::vector<std::int32_t> reached;
  if (auto dir = os::Dir::open(root)) {
    if (const auto info = dir->info()) reached.push_back(info->dev);
  }
  std::vector<bool> used(found.size(), false);
  for (bool grew = true; grew;) {
    grew = false;
    for (std::size_t i = 0; i < found.size(); ++i) {
      if (used[i] || !std::ranges::contains(reached, found[i].parent_dev)) continue;
      used[i] = true;
      grew = true;
      if (!std::ranges::contains(reached, found[i].dev)) reached.push_back(found[i].dev);
    }
  }
  for (std::size_t i = 0; i < found.size(); ++i) {
    if (!used[i]) {
      plan.warnings.push_back(std::format(
          "--cross {}: the folder that holds it is on another file system that the scan does not "
          "enter; add --cross for that mount point too; not used",
          to_utf8_lossy(found[i].path.generic_string())));
      continue;
    }
    if (!plan.allows(found[i].dev)) plan.devices.push_back(found[i].dev);
    plan.points.push_back(std::move(found[i]));
  }
  return plan;
}

}  // namespace maior
