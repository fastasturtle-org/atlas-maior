#include "removal/target.h"

#include <algorithm>
#include <format>

#include "removal/mount.h"
#include "util/path_root.h"
#include "util/utf8.h"

namespace maior::removal {
namespace {

std::unexpected<CheckFailure> changed(std::string message) {
  return std::unexpected(CheckFailure{.error = CheckError::changed, .message = std::move(message)});
}

std::unexpected<CheckFailure> refused(std::string message) {
  return std::unexpected(
      CheckFailure{.error = CheckError::protected_item, .message = std::move(message)});
}

std::string joined(std::span<const std::string> names) {
  std::string path;
  for (const std::string& name : names) {
    if (!path.empty()) path += '/';
    path += name;
  }
  return to_utf8_lossy(path);
}

bool same_parent(const TreeItem& item, std::size_t index, const os::DirInfo& dir) {
  return index < item.parents.size() && dir.file_id &&
         item.parents[index] == os::FileIdentity{dir.dev, dir.file_id};
}

}  // namespace

bool matches_tree(const os::Entry& disk, const TreeItem& item) {
  if (item.dir)
    return disk.kind == os::Kind::dir && disk.file_id &&
           item.folder == os::FileIdentity{disk.dev, disk.file_id};
  if (disk.kind == os::Kind::dir) return false;
  if (item.hard_link && (disk.kind != os::Kind::file || !disk.file_id ||
                         *item.hard_link != os::FileIdentity{disk.dev, disk.file_id}))
    return false;
  const bool size =
      disk.logical == item.logical || (!item.hard_link && item.logical == 0 && disk.link_count > 1);
  const bool time = !item.modified || disk.modified == *item.modified;
  return size && time;
}

std::string_view drive_refusal(os::DriveRefusal reason, os::Kind reserved_kind) {
  if (reason == os::DriveRefusal::other_owner) return "a folder owned by another user or group";
  const bool reserved = reason == os::DriveRefusal::reserved_name;
  if (reserved && reserved_kind == os::Kind::dir) return "a reserved system folder";
  if (reason == os::DriveRefusal::file || (reserved && reserved_kind == os::Kind::file))
    return "a file at the root of the drive";
  return "an unverified item at the root of the drive";
}

namespace {

struct ReviewedChild {
  std::string_view path;
  os::FileIdentity identity;
  const os::Dir& parent;
};

std::optional<std::vector<os::FileIdentity>> collect_protected(const Places& places,
                                                               const ReviewedChild* review) {
  const auto prefix = root_size(places.root);
  const std::string volume = prefix ? std::string(places.root.substr(0, prefix)) : "/";
  std::vector<std::string> paths{volume, places.root};
  // A home folder, its Library and every folder that holds it.
  const auto add_home = [&](std::string home) {
    const std::size_t root = root_size(home);
    if (root == 0) return;
    paths.push_back(home + "/Library");
    while (home.size() > root) {
      paths.push_back(home);
      home.resize(std::max(home.rfind('/'), root));
    }
  };
  if (!places.home.empty()) add_home(places.home);
  // The home of the user database, also when $HOME names another folder.
  const auto user = os::home_directory();
  if (review &&
      (!user || protected_reason(review->path, {places.root, *user}, Ownership::verified)))
    return std::nullopt;
  if (user && *user != places.home) add_home(*user);
  bool seen = false;
  bool complete = true;
  const auto collect = [&](const os::Dir& top) {
    os::EntryBuffer buffer(16 * 1024);
    const auto listed =
        top.read_entries(buffer, [&](const std::expected<os::Entry, os::EntryError>& entry) {
          if (!entry) {
            complete = false;
            return;
          }
          const std::string path = volume + std::string(entry->name);
          // Exempt exactly one listing row. Removing its ID from the completed list would
          // also remove protection for home or another protected alias of the same folder.
          if (review) {
            const os::FileIdentity id{entry->dev, entry->file_id};
            if (path == review->path) {
              if (seen || entry->kind != os::Kind::dir || id != review->identity) complete = false;
              seen = true;
              return;
            }
            if (id == review->identity) complete = false;
          }
          if (drive_child(path, places) && entry->kind == os::Kind::dir &&
              top.owned_folder_at(entry->name) == os::FileIdentity{entry->dev, entry->file_id} &&
              !protected_reason(path, places, Ownership::verified))
            return;
          paths.push_back(path);
        });
    if (!listed) complete = false;
  };
  if (review) {
    collect(review->parent);
    if (!seen || !complete) return std::nullopt;
  } else if (auto top = os::Dir::open(volume)) {
    collect(*top);
  }
  std::vector<os::FileIdentity> ids;
  for (const std::string& path : paths) {
    if (const auto id = os::identity_of(path)) ids.push_back(*id);
  }
  return ids;
}

}  // namespace

std::vector<os::FileIdentity> protected_identities(const Places& places) {
  return *collect_protected(places, nullptr);
}

bool Target::drive_owner_unchanged() const {
#if defined(_WIN32)
  if (reviewed_) return reviewed_->unchanged();
#endif
  return parent_.owned_folder_at(name_) == identity();
}

std::expected<os::Dir, std::error_code> Target::enter_for_removal() const {
#if defined(_WIN32)
  if (reviewed_) return reviewed_->enter();
#endif
  return parent_.open_at(name_.c_str());
}

std::expected<void, std::error_code> Target::remove_folder() const {
#if defined(_WIN32)
  if (reviewed_) return reviewed_->remove();
#endif
  return parent_.remove_at(name_, true);
}

bool matches_drive_review(const os::DriveReview& recorded, const os::DriveReview& current,
                          std::span<const os::FileIdentity> protected_ids) {
  return recorded == current && current.identity.dev && current.identity.file_id &&
         current.creation_ticks && !current.account_sid.empty() && !current.owner_sid.empty() &&
         current.account_sid != current.owner_sid &&
         !std::ranges::contains(protected_ids, current.identity);
}

#if defined(_WIN32)
namespace {

struct Candidate {
  os::Dir parent;
  os::ReviewedDriveFolder folder;
};

std::expected<Candidate, CheckFailure> review_candidate(std::string_view path, const Places& places,
                                                        const os::DriveReview* recorded,
                                                        bool for_removal) {
  if (!drive_child(path, places) || protected_reason(path, places, Ownership::verified) ||
      !os::ReviewedDriveFolder::local_drive(places.root))
    return refused("this item is not an ordinary local drive folder");
  auto parent = os::Dir::open(places.root);
  if (!parent) return changed("the scanned drive cannot be opened");
  auto folder = os::ReviewedDriveFolder::open(*parent, places.root, path.substr(places.root.size()),
                                              for_removal);
  if (!folder)
    return refused(for_removal ? "the reviewed drive folder changed or Windows denied access"
                               : "the drive folder or its owner cannot be verified");
  const auto& current = folder->review();
  const ReviewedChild child{path, current.identity, *parent};
  const auto ids = collect_protected(places, &child);
  if (!ids) return refused("the drive folder is protected or its identity cannot be verified");
  if (!matches_drive_review(recorded ? *recorded : current, current, *ids) || !folder->unchanged())
    return changed("the reviewed folder changed or is now protected");
  return Candidate{std::move(*parent), std::move(*folder)};
}

}  // namespace

std::optional<os::DriveReview> drive_review_at(std::string_view path, const Places& places) {
  const auto candidate = review_candidate(path, places, nullptr, false);
  if (!candidate) return std::nullopt;
  return candidate->folder.review();
}

std::expected<Target, CheckFailure> open_reviewed_target(const TreeItem& item, const Places& places,
                                                         const os::DriveReview& review,
                                                         bool for_removal) {
  if (item.root != places.root || !item.dir || item.names.size() != 1 || item.parents.size() != 1 ||
      !item.folder || *item.folder != review.identity || !review.identity.file_id)
    return changed("the reviewed folder does not match the scan");
  auto candidate = review_candidate(item.root + item.names.front(), places, &review, for_removal);
  if (!candidate) return std::unexpected(candidate.error());
  const auto parent = candidate->parent.info();
  const auto disk = candidate->parent.stat_at(item.names.front());
  if (!parent || !same_parent(item, 0, *parent) || !disk || disk->mount_point ||
      disk->dev != parent->dev || !matches_tree(*disk, item))
    return changed("the drive or reviewed folder changed since the scan");
  Target target(std::move(candidate->parent), item.names.front(), *disk, true);
  target.reviewed_ = std::move(candidate->folder);
  return target;
}

#else
std::optional<os::DriveReview> drive_review_at(std::string_view, const Places&) {
  return std::nullopt;
}

std::expected<Target, CheckFailure> open_reviewed_target(const TreeItem&, const Places&,
                                                         const os::DriveReview&, bool) {
  return refused("manual drive folder review requires Windows");
}
#endif

namespace {

std::expected<Target, CheckFailure> locate(const TreeItem& item) {
  if (item.names.empty()) return refused("the scanned folder");
  auto dir = os::Dir::open(item.root);
  if (!dir)
    return changed(std::format("the scanned folder cannot be opened: {}", dir.error().message()));
  const auto root = dir->info();
  if (!root)
    return changed(std::format("the scanned folder cannot be read: {}", root.error().message()));
  if (!same_parent(item, 0, *root)) return changed("the scanned folder changed; rescan first");
  const std::span<const std::string> names(item.names);
  // The chosen root can itself be a mount. Only steps below it must stay on that mount.
  const auto check_step = [&](const auto& child,
                              std::size_t depth) -> std::expected<void, CheckFailure> {
    const auto mount = check_mount(root->dev, root->mount_id, child);
    if (mount == MountCheck::same) return {};
    const auto path = joined(names.first(depth));
    if (mount == MountCheck::unknown) return refused(std::format("{}: {}", path, kUnknownMount));
    if (child.dev != root->dev && depth < names.size()) {
      return refused(std::format(
          "{} is on another file system (a mount point); the delete does not go across it", path));
    }
    return refused(std::format("{} is a mount point", path));
  };
  for (std::size_t i = 0; i + 1 < names.size(); ++i) {
    auto next = dir->open_at(names[i].c_str());
    if (!next) {
      return changed(std::format("{} is not a folder that can be opened any more: {}",
                                 joined(names.first(i + 1)), next.error().message()));
    }
    const auto info = next->info();
    if (!info) {
      return changed(std::format("{} cannot be read any more: {}", joined(names.first(i + 1)),
                                 info.error().message()));
    }
    if (auto step = check_step(*info, i + 1); !step)
      return std::unexpected(std::move(step.error()));
    if (!same_parent(item, i + 1, *info)) {
      return changed(
          std::format("{} changed since the scan; rescan first", joined(names.first(i + 1))));
    }
    dir = std::move(next);
  }
  const auto disk = dir->stat_at(names.back());
  if (!disk) {
    return changed(std::format("{} is gone: {}", joined(names), disk.error().message()));
  }
  if (auto step = check_step(*disk, names.size()); !step)
    return std::unexpected(std::move(step.error()));
  const bool top = item.root.size() == 3 && is_root(item.root) && names.size() == 1;
  return Target(std::move(*dir), names.back(), *disk, top);
}

}  // namespace

std::expected<Target, CheckFailure> open_target(const TreeItem& item,
                                                std::span<const os::FileIdentity> protected_ids) {
  auto found = locate(item);
  if (!found) return found;
  if (!matches_tree(found->entry(), item)) {
    return changed(std::format("{} changed since the scan; rescan first", joined(item.names)));
  }
  if (std::ranges::contains(protected_ids, found->identity())) {
    return refused(std::format("{} is a protected folder under another name", joined(item.names)));
  }
  if (found->drive_child() && (!item.dir || !found->drive_owner_unchanged())) {
    return refused("only verified user-owned folders can be deleted at the top of a drive");
  }
  return found;
}

namespace {

// The entry of exactly this name in a folder that was just opened; nullopt if there is none.
std::optional<os::Entry> listed(const os::Dir& dir, std::string_view name,
                                os::EntryBuffer& buffer) {
  std::optional<os::Entry> found;
  (void)dir.read_entries(buffer, [&](const std::expected<os::Entry, os::EntryError>& entry) {
    if (entry && !found && entry->name == name) found = *entry;
  });
  return found;
}

std::expected<void, CheckFailure> check_one(const Target& member, const TreeItem& item,
                                            os::EntryBuffer& buffer) {
  const std::string shown = joined(item.names);
  if (item.names.empty()) return changed("an excluded item has no name");
  auto dir = member.parent().open_at(member.name().c_str());
  if (!dir) return changed(std::format("{} cannot be opened: {}", shown, dir.error().message()));
  const auto top = dir->info();
  if (!top || check_mount(member.entry().dev, member.entry().mount_id, *top) != MountCheck::same ||
      !same_parent(item, 0, *top) ||
      os::FileIdentity{top->dev, top->file_id} != member.identity()) {
    return changed(
        std::format("the marked item that holds the excluded item {} was replaced", shown));
  }
  for (std::size_t i = 0; i < item.names.size(); ++i) {
    auto entry = listed(*dir, item.names[i], buffer);
    if (!entry) return changed(std::format("the excluded item {} is gone or renamed", shown));
    if (i + 1 == item.names.size()) {
      // NTFS can cache different sizes under different names. Keep the exact-name check
      // above and use the current size from the same file, opened without following links.
      if (item.hard_link) {
        const auto live = dir->stat_at(item.names[i]);
        if (!live || live->dev != entry->dev || live->file_id != entry->file_id ||
            live->kind != entry->kind)
          return changed(std::format("the excluded item {} changed since the scan", shown));
        entry = *live;
      }
      if (!matches_tree(*entry, item) || entry->dev != top->dev) {
        return changed(std::format("the excluded item {} changed since the scan", shown));
      }
      return {};
    }
    if (entry->kind != os::Kind::dir ||
        check_mount(top->dev, top->mount_id, *entry) != MountCheck::same) {
      return changed(std::format("the way to the excluded item {} changed", shown));
    }
    auto next = dir->open_at(item.names[i].c_str());
    if (!next) return changed(std::format("the way to the excluded item {} changed", shown));
    const auto info = next->info();
    if (!info || check_mount(top->dev, top->mount_id, *info) != MountCheck::same ||
        !same_parent(item, i + 1, *info) || info->dev != entry->dev ||
        info->file_id != entry->file_id) {
      return changed(std::format("the way to the excluded item {} changed", shown));
    }
    dir = std::move(next);
  }
  return {};
}

}  // namespace

std::expected<void, CheckFailure> check_kept(const Target& member, std::span<const TreeItem> kept) {
  if (kept.empty()) return {};
  if (!member.dir()) return changed("a file has no excluded items");
  os::EntryBuffer buffer;
  for (const TreeItem& item : kept) {
    if (auto checked = check_one(member, item, buffer); !checked) return checked;
  }
  return {};
}

std::expected<void, CheckFailure> still_same(const Target& target, const TreeItem& item) {
  // A new mount over an ancestor is invisible through the parent held across the dialog.
  const auto found = locate(item);
  if (!found) return std::unexpected(found.error());
  if (found->identity() != target.identity() || found->dir() != target.dir()) {
    return changed(std::format("{} was replaced by another item", to_utf8_lossy(target.name())));
  }
  if (target.drive_child() && !target.drive_owner_unchanged()) {
    return refused("the drive folder is no longer an ordinary folder owned by this user");
  }
  return {};
}

}  // namespace maior::removal
