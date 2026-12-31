#include "server/mount_scan.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <utility>

#include "query/node.h"
#include "removal/mount.h"
#include "removal/protection.h"
#include "scan/os.h"
#include "server/scan_tree.h"
#include "util/saturate.h"

namespace maior::server {
namespace {

using tree::NodeRef;
using tree::Tree;
using Identity = os::FileIdentity;

bool under(std::string_view path, std::string_view prefix) {
  return path == prefix || (path.starts_with(prefix) && path[prefix.size()] == '/');
}

constexpr auto kChanged = "The mounted folder or a parent changed. Rescan the map and try again.";

struct Opened {
  os::Dir dir;
  CrossPoint point;
};

// The CLI may follow a link at the chosen root. A later request must not follow a replacement
// there or anywhere below it. The server's root is already canonical.
std::expected<os::Dir, std::string> open_root(std::string_view root) {
  if (!root.starts_with('/') || !removal::plain_path(root)) return std::unexpected(kChanged);
  auto dir = os::Dir::open("/");
  for (const auto& part : std::filesystem::path(root).relative_path()) {
    if (!dir) return std::unexpected(kChanged);
    dir = dir->open_at(part.string().c_str());
  }
  if (!dir) return std::unexpected(kChanged);
  return std::move(*dir);
}

bool listed_mount(const os::Dir& parent, const os::DirInfo& info, const std::string& name,
                  const api::MountIdentity& saved, const os::Entry& entry) {
#if defined(__APPLE__)
  // getattrlistbulk describes the covered directory on the parent volume. stat_at sees
  // the mounted root instead. Compare the listing with the listing, then stat with the fd.
  os::EntryBuffer buffer;
  bool found = false;
  const auto listed = parent.read_entries(buffer, [&](const auto& item) {
    if (item && item->name == name &&
        check_cross_entry(*item, info.dev) == CrossCheck::mount_point &&
        saved.identity == Identity{item->dev, item->file_id})
      found = true;
  });
  return listed && found && entry.kind == os::Kind::dir;
#else
  (void)parent;
  (void)name;
  return removal::check_mount(info.dev, info.mount_id, entry) == removal::MountCheck::boundary &&
         saved.identity == Identity{entry.dev, entry.file_id} &&
         (!saved.mount_id || saved.mount_id == entry.mount_id);
#endif
}

std::expected<Opened, std::string> open_mount(const api::ReadyScan& previous, NodeRef node) {
  const Tree& tree = *previous.tree;
  const std::string path = tree.path(node);
  const auto saved = std::ranges::find(previous.skipped_mounts, path, &api::MountIdentity::path);
  if (saved == previous.skipped_mounts.end() || !saved->identity.file_id ||
      !removal::plain_path(path) || system_mount(path, os::system_name()))
    return std::unexpected(kChanged);
  auto dir = open_root(tree.name(tree::kRoot));
  if (!dir) return std::unexpected(dir.error());
  auto info = dir->info();
  if (!info || tree.folder_identity(tree::kRoot) != Identity{info->dev, info->file_id})
    return std::unexpected(kChanged);
  for (const NodeRef step : tree.ancestors(node)) {
    if (step == tree::kRoot) continue;
    const auto name = std::string(tree.name(step));
    auto child = dir->open_at(name.c_str());
    if (!child) return std::unexpected(kChanged);
    const auto actual = child->info();
    if (!actual || tree.folder_identity(step) != Identity{actual->dev, actual->file_id})
      return std::unexpected(kChanged);
    const auto boundary = removal::check_mount(info->dev, info->mount_id, *actual);
    const bool crossed =
        std::ranges::contains(previous.crossed_mounts, tree.path(step), &api::CrossedMount::path);
    if (boundary == removal::MountCheck::unknown ||
        (boundary == removal::MountCheck::boundary) != crossed)
      return std::unexpected(kChanged);
    dir = std::move(*child);
    info = actual;
  }
  const std::string name(tree.name(node));
  const auto listed = dir->stat_at(name);
  if (!listed || listed->kind != os::Kind::dir || !listed_mount(*dir, *info, name, *saved, *listed))
    return std::unexpected(kChanged);
  auto mounted = dir->open_at(name.c_str());
  if (!mounted)
    return std::unexpected(
        std::format("Could not open the mounted folder: {}", mounted.error().message()));
  const auto root = mounted->info();
  if (!root || !root->file_id || root->dev != listed->dev || root->file_id != listed->file_id ||
      (listed->mount_id && listed->mount_id != root->mount_id))
    return std::unexpected(kChanged);
#if defined(__linux__)
  if (removal::check_mount(info->dev, info->mount_id, *root) != removal::MountCheck::boundary)
    return std::unexpected(kChanged);
  if (!mounted->scannable_mount()) return std::unexpected("This system mount cannot be scanned.");
#endif
  return Opened{std::move(*mounted),
                {.path = path,
                 .name = name,
                 .parent_dev = info->dev,
                 .parent_id = info->file_id,
                 .dev = root->dev,
                 .root_id = root->file_id,
                 .pinned = true,
                 .mount_id = root->mount_id,
                 .parent_mount_id = info->mount_id}};
}

void merge_errors(const api::ReadyScan& previous, ScanOutcome& outcome) {
  outcome.errors = saturating_add(previous.stats.errors, outcome.errors);
  if (previous.stats.denied && outcome.denied)
    outcome.denied = saturating_add(*previous.stats.denied, *outcome.denied);
  else if (previous.stats.errors)
    outcome.denied.reset();
  auto& sample = outcome.read_errors;
  sample.insert(sample.end(), previous.read_errors.begin(), previous.read_errors.end());
  std::ranges::sort(sample, {},
                    [](const api::ReadError& issue) { return std::filesystem::path(issue.path); });
  std::size_t keep = 0, room = 4096;
  for (const auto& entry : sample) {
    if (keep == 20 || entry.path.size() > room) break;
    room -= entry.path.size();
    ++keep;
  }
  sample.resize(keep);
}

}  // namespace

bool system_mount(std::string_view path, std::string_view system) {
  if (system == "Linux")
    return under(path, "/proc") || under(path, "/sys") || under(path, "/dev") ||
           under(path, "/run");
  if (system != "macOS") return true;
  for (const auto* prefix :
       {"/dev", "/.vol", "/net", "/home", "/private/var/run", "/System/Volumes/VM",
        "/System/Volumes/Preboot", "/System/Volumes/Update", "/System/Volumes/xarts",
        "/System/Volumes/iSCPreboot", "/System/Volumes/Hardware"}) {
    if (under(path, prefix)) return true;
  }
  return false;
}

std::expected<ScanOutcome, std::string> scan_mount(const ScanFunction& scan,
                                                   const api::ReadyScan& previous, NodeRef node,
                                                   ScanProgress& progress, std::stop_token stop) {
  const Tree& base = *previous.tree;
  if (!previous.is_not_entered(node) || !base.contains(node) || !base.is_dir(node) ||
      node == tree::kRoot || base.child_count(node))
    return std::unexpected(kChanged);
  auto opened = open_mount(previous, node);
  if (!opened) return std::unexpected(opened.error());
  auto& point = opened->point;
  const Identity mounted{point.dev, point.root_id};
  const std::string path = point.path.generic_string();
  // A bind mount can show an entire directory twice, including files with a single link.
  // Only volumes already present in the map can overlap the requested branch.
  std::vector<Identity> roots;
  const auto remember = [&](NodeRef root) {
    const auto id = base.folder_identity(root);
    if (id && id->dev == mounted.dev) roots.push_back(*id);
  };
  remember(tree::kRoot);
  for (const auto& volume : previous.crossed_mounts) {
    if (auto root = query::resolve(base, volume.path)) remember(*root);
  }
  if (!roots.empty()) {
    for (std::uint32_t i = 0; i < base.size(); ++i) {
      if (stop.stop_requested()) return std::unexpected("Scan stopped.");
      const NodeRef other(i);
      if (base.is_dir(other) && base.folder_identity(other) == mounted)
        return std::unexpected("This mounted folder is already in the map.");
    }
  }
  progress.opened_mount.emplace(std::move(opened->dir));
  auto outcome = scan(path, progress, stop);
  progress.opened_mount.reset();
  if (!outcome) return std::unexpected(outcome.error());
  if (stop.stop_requested()) return std::unexpected("Scan stopped.");
  if (outcome->tree.folder_identity(tree::kRoot) != mounted) return std::unexpected(kChanged);
  if (!roots.empty()) {
    for (std::uint32_t i = 0; i < outcome->tree.size(); ++i) {
      if (stop.stop_requested()) return std::unexpected("Scan stopped.");
      const auto id = outcome->tree.folder_identity(NodeRef(i));
      if (id && std::ranges::contains(roots, *id))
        return std::unexpected("This mounted folder contains a folder already in the map.");
    }
  }
  std::vector<std::string> missing;
  for (const auto old : previous.not_entered)
    if (old != node) missing.push_back(base.path(old));
  for (const auto skipped : outcome->not_entered) missing.push_back(outcome->tree.path(skipped));
  for (const auto& old : previous.skipped_mounts)
    if (old.path != path) outcome->skipped_mounts.push_back(old);
  outcome->tree = tree::with_mount(base, node, outcome->tree, os::page_memory(), stop);
  if (stop.stop_requested()) return std::unexpected("Scan stopped.");
  outcome->not_entered = nodes_of(outcome->tree, missing);
  outcome->crossed_mounts = previous.crossed_mounts;
  outcome->crossed_mounts.push_back({path});
  std::ranges::sort(outcome->crossed_mounts, {}, &api::CrossedMount::path);
  for (auto& volume : outcome->crossed_mounts) {
    const auto root = query::resolve(outcome->tree, volume.path);
    if (!root) return std::unexpected(kChanged);
    volume.allocated = outcome->tree.allocated(*root);
  }
  merge_errors(previous, *outcome);
  outcome->shared_clones |= previous.stats.shared_clones;
  // The held directory is stable, but its original name may have been replaced during the scan.
  const auto current = open_mount(previous, node);
  if (!current || current->point.dev != point.dev || current->point.root_id != point.root_id ||
      current->point.mount_id != point.mount_id)
    return std::unexpected(kChanged);
  outcome->added_mount = std::move(point);
  return outcome;
}

}  // namespace maior::server
