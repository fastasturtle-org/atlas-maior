#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "removal/protection.h"
#include "scan/os.h"
#include "util/drive_review.h"

#if defined(_WIN32)
#include "scan/windows_drive_review.h"
#endif

namespace maior::removal {

// What the tree knows of the item to delete.
struct TreeItem {
  std::string root;                // the scan root, an absolute path
  std::vector<std::string> names;  // from a child of the root down to the item
  bool dir = false;
  std::uint64_t logical = 0;  // actual length when the scan identified a hard link
  std::optional<UnixTime> modified;
  std::optional<os::FileIdentity> folder;  // the target itself, for a directory
  std::vector<os::FileIdentity> parents;   // one per name, starting at root or the marked member
  std::optional<os::FileIdentity> hard_link;
};

enum class CheckError { protected_item, changed };

struct CheckFailure {
  CheckError error = CheckError::changed;
  std::string message;
};

// The item on disk, found from the root one folder at a time without following links. Holds its
// parent open for the removal, even when the path is rechecked after the dialog.
class Target {
 public:
  Target(os::Dir parent, std::string name, os::Entry entry, bool drive_child = false)
      : parent_(std::move(parent)),
        name_(std::move(name)),
        entry_(entry),
        drive_child_(drive_child) {}

  [[nodiscard]] const os::Dir& parent() const { return parent_; }
  [[nodiscard]] const std::string& name() const { return name_; }
  [[nodiscard]] bool dir() const { return entry_.kind == os::Kind::dir; }
  [[nodiscard]] bool drive_child() const { return drive_child_; }
  [[nodiscard]] bool drive_owner_unchanged() const;
  [[nodiscard]] std::expected<os::Dir, std::error_code> enter_for_removal() const;
  [[nodiscard]] std::expected<void, std::error_code> remove_folder() const;
  [[nodiscard]] os::FileIdentity identity() const { return {entry_.dev, entry_.file_id}; }
  // As lstat gave it at the check; the name is empty.
  [[nodiscard]] const os::Entry& entry() const { return entry_; }

 private:
  os::Dir parent_;
  std::string name_;
  os::Entry entry_;
  bool drive_child_;
#if defined(_WIN32)
  std::optional<os::ReviewedDriveFolder> reviewed_;
  friend std::expected<Target, CheckFailure> open_reviewed_target(const TreeItem&, const Places&,
                                                                  const os::DriveReview&, bool);
#endif
};

// Check the real size and time, and the identity of recorded hard links and directories.
[[nodiscard]] bool matches_tree(const os::Entry& disk, const TreeItem& item);

[[nodiscard]] std::string_view drive_refusal(os::DriveRefusal reason,
                                             os::Kind reserved_kind = os::Kind::other);

// Device and inode of the volume root, its protected children, home and its ancestors,
// ~/Library and the scan root, with
// links followed: another spelling of one of them is caught by its identity. The home folder of
// the user database and its Library count too, also when places.home is another folder.
[[nodiscard]] std::vector<os::FileIdentity> protected_identities(const Places& places);

[[nodiscard]] std::expected<Target, CheckFailure> open_target(
    const TreeItem& item, std::span<const os::FileIdentity> protected_ids);

[[nodiscard]] std::optional<os::DriveReview> drive_review_at(std::string_view path,
                                                             const Places& places);
[[nodiscard]] bool matches_drive_review(const os::DriveReview& recorded,
                                        const os::DriveReview& current,
                                        std::span<const os::FileIdentity> protected_ids);
[[nodiscard]] std::expected<Target, CheckFailure> open_reviewed_target(
    const TreeItem& item, const Places& places, const os::DriveReview& review,
    bool for_removal = false);

// Each kept item (its names start below the member) is found from the open member one folder at
// a time, by its exact name in the listing, so a rename that only changes case does not match. It
// must be the item of the tree: same kind and, for a file, the same size and time. A failure
// names the first kept item that is not.
[[nodiscard]] std::expected<void, CheckFailure> check_kept(const Target& member,
                                                           std::span<const TreeItem> kept);

// Recheck the whole path and the target identity (device, inode, kind) after the dialog.
[[nodiscard]] std::expected<void, CheckFailure> still_same(const Target& target,
                                                           const TreeItem& item);

}  // namespace maior::removal
