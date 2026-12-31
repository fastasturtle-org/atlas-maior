#pragma once

#include <algorithm>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "api/file_groups.h"
#include "query/treemap.h"
#include "removal/set_selection.h"
#include "rules/entities.h"
#include "rules/index.h"
#include "rules/model.h"
#include "store/shape_map.h"
#include "tree/tree.h"

namespace maior::api {

struct ScanStats {
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint64_t errors = 0;
  std::uint64_t elapsed_ms = 0;
  std::uint64_t finished_unix_ms = 0;
  bool mft = false;
  std::string fallback;
  std::optional<std::uint64_t> denied;
  bool shared_clones = false;
};

struct ReadError {
  std::string path;
  bool listing = false;
  bool denied = false;
};

struct MountIdentity {
  std::string path;
  os::FileIdentity identity;
  std::uint64_t mount_id = 0;
};

struct CrossedMount {
  std::string path;
  std::uint64_t allocated = 0;  // the entire subtree, including nested mounts
  bool added = false;           // added to an existing map, including on subsequent rescans

  [[nodiscard]] bool contains(std::string_view item) const {
    return item == path || (item.starts_with(path) && item[path.size()] == '/');
  }

  [[nodiscard]] bool below(std::string_view folder) const {
    return path.size() > folder.size() && path.starts_with(folder) &&
           (folder.ends_with('/') || path[folder.size()] == '/');
  }
};

// A finished scan. Shared, so a request keeps its tree while a rescan replaces it.
struct ReadyScan {
  std::uint64_t id = 0;
  std::shared_ptr<const tree::Tree> tree;
  ScanStats stats;
  // Made on the first breakdown request: 1 byte per node, about 0.3 s for 6.4 M nodes.
  std::shared_ptr<FileGroups> file_groups = std::make_shared<FileGroups>();
  // Folders on another file system that the scan did not enter; sorted.
  std::vector<tree::NodeRef> not_entered;
  std::vector<ReadError> read_errors;
  // Paths survive the renumbering of the tree after removing an unrelated item.
  std::vector<CrossedMount> crossed_mounts;
  std::vector<MountIdentity> skipped_mounts;  // server only, never on the wire

  [[nodiscard]] bool is_not_entered(tree::NodeRef node) const {
    return std::ranges::binary_search(not_entered, node);
  }

  [[nodiscard]] const CrossedMount* overlaps_added_mount(std::string_view path) const {
    for (const auto& mount : crossed_mounts) {
      if (mount.added && (mount.contains(path) || mount.below(path))) return &mount;
    }
    return nullptr;
  }

  // A pre-existing exclusion may already protect a whole mount. An exclusion
  // below the mount, or one covering only a different mount, cannot do that.
  [[nodiscard]] const CrossedMount* pauses_mark(const auto& member) const {
    for (const auto& mount : crossed_mounts) {
      if (!mount.added) continue;
      if (mount.contains(member.path)) return &mount;
      if (mount.below(member.path) && std::ranges::none_of(member.kept, [&](const auto& kept) {
            return mount.path == kept.path || mount.below(kept.path);
          }))
        return &mount;
    }
    return nullptr;
  }
};

enum class ExpectedSource { last_scan, volume };

// How many items (files and folders) the running scan will likely count, and from where.
struct ExpectedItems {
  std::uint64_t items = 0;
  ExpectedSource source = ExpectedSource::last_scan;

  bool operator==(const ExpectedItems&) const = default;
};

// The live map of a running scan: its revision grows when an item changed; final once the walk
// has ended and the sizes are those of the scan result.
struct LiveMapStatus {
  std::uint64_t revision = 0;
  bool final = false;
};

struct ScanningMount {
  tree::NodeRef node;
  std::string path;
};

struct Progress {
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t allocated = 0;
  std::uint64_t elapsed_ms = 0;
  std::optional<ExpectedItems> expected;
  std::optional<LiveMapStatus> map;
  std::optional<ScanningMount> mount;
};

// cancelled: the first scan was stopped, so there is no tree.
enum class ScanState { scanning, ready, failed, cancelled };

// The volume of the scan root, read at the time of the request.
struct Volume {
  std::uint64_t total = 0;
  std::uint64_t free = 0;  // free for the user of the server
};

enum class DeleteState { idle, confirming, removing, done, cancelled, failed };

// The last delete, or idle. Counts only: no ids of removed items.
struct DeleteProgress {
  DeleteState state = DeleteState::idle;
  std::uint64_t attempt = 0;  // optional client correlation number, never authority to remove
  bool busy = false;          // includes preparation and the other kind of removal
  std::uint64_t scan_id = 0;  // of the request
  tree::NodeRef node;         // in that scan
  std::string path;
  std::uint64_t total_files = 0;
  std::uint64_t total_bytes = 0;
  std::uint64_t removed_files = 0;
  std::uint64_t removed_bytes = 0;
  std::string current;       // the direct child of the item that is being removed
  std::uint64_t errors = 0;  // entries (files and folders) that could not be removed
  std::uint64_t denied = 0;  // of the errors: permission denied
  std::uint64_t locked = 0;  // of the errors: a lock flag on the entry or its folder
  std::vector<std::string> messages;
  std::optional<std::string> problem;    // why the job failed as a whole
  std::optional<std::string> log_error;  // the delete log could not be written
  std::optional<std::uint64_t> new_scan_id;
  tree::NodeRef parent = tree::kNoNode;  // of the item, in the new scan
  bool rescan = false;
  std::uint64_t elapsed_ms = 0;
};

enum class DeleteError {
  off,
  delete_running,
  scan_running,
  not_ready,
  stale_scan,
  not_found,
  protected_item,
  changed,
  not_in_set,
  set_full,
  set_empty,
  stale_revision,
  set_unavailable,
  nothing_to_undo
};

struct DeleteRefusal {
  DeleteError error = DeleteError::off;
  std::string message;
  std::uint64_t scan_id = 0;  // the current one, for stale_scan
};

enum class RescanStart { started, scan_running, delete_running };

enum class MountStart {
  started,
  scan_running,
  delete_running,
  not_ready,
  stale_scan,
  not_found,
  not_mount,
  protected_mount,
  unsupported
};

// An item of the delete set, found in the ready tree by its path, or gone (node kNoNode).
struct SetKept {
  std::uint64_t entry = 0;
  std::string path;
  tree::NodeRef node = tree::kNoNode;
  std::uint64_t allocated = 0;
  std::uint64_t files = 0;
  std::optional<std::string> changed;  // only when asked: why the disk check of the item fails
  std::optional<std::string> unsure;   // why the delete cannot hold it; its place is skipped
};

struct SetMember {
  std::uint64_t entry = 0;
  std::string path;
  tree::NodeRef node = tree::kNoNode;
  bool dir = false;
  std::uint64_t allocated = 0;  // without the kept items
  std::uint64_t files = 0;
  std::uint64_t kept_allocated = 0;
  std::optional<std::string> changed;  // only when asked: why the disk check fails now
  std::vector<SetKept> kept;
  bool owner_reviewed = false;
  // A changed kind or a newly included mount. Only for navigation while the mark is paused.
  tree::NodeRef paused_node = tree::kNoNode;
};

// Largest first, gone members last. Totals count the members in the tree.
struct SetView {
  std::uint64_t scan_id = 0;  // 0: no ready tree
  std::uint64_t revision = 0;
  std::uint64_t present = 0;
  std::uint64_t allocated = 0;
  std::uint64_t files = 0;
  std::uint64_t kept = 0;
  bool hard_links = false;  // at least one known hard link would be removed
  std::vector<SetMember> members;
  // Members of the set file that the start dropped, and why; until the set changes.
  std::vector<std::string> warnings;
};

enum class SetResult { added, kept, present, inside };

struct SetEditDone {
  SetResult result = SetResult::added;
  std::uint64_t absorbed = 0;
  std::uint64_t revision = 0;
};

struct SetRemoveDone {
  std::uint64_t removed = 0;  // members taken out
  std::uint64_t revision = 0;
};

struct SetSummary {
  std::uint64_t revision = 0;
  std::uint64_t places = 0;
};

enum class MemberState { waiting, removing, removed, skipped, failed, not_reached };

struct MemberProgress {
  std::string path;
  MemberState state = MemberState::waiting;
  std::optional<std::string> reason;  // why it was skipped
  std::uint64_t estimate_files = 0;
  std::uint64_t estimate_bytes = 0;
  std::uint64_t removed_files = 0;
  std::uint64_t removed_bytes = 0;
  std::uint64_t errors = 0;  // entries (files and folders) that could not be removed
  std::uint64_t denied = 0;  // of the errors: permission denied
  std::uint64_t locked = 0;  // of the errors: a lock flag on the entry or its folder
  std::vector<std::string> messages;
};

// The last set delete, or idle.
struct SetDeleteProgress {
  DeleteState state = DeleteState::idle;
  std::uint64_t attempt = 0;
  bool busy = false;
  std::uint64_t scan_id = 0;
  std::uint64_t total_files = 0;
  std::uint64_t total_bytes = 0;
  std::optional<std::size_t> current;  // index into members
  std::vector<MemberProgress> members;
  std::uint64_t errors = 0;  // the sums of the members
  std::uint64_t denied = 0;
  std::uint64_t locked = 0;
  std::optional<std::string> problem;    // why the job failed as a whole
  std::optional<std::string> log_error;  // the delete log could not be written
  std::optional<std::uint64_t> new_scan_id;
  bool rescan = false;
  std::uint64_t elapsed_ms = 0;
};

enum class RulesPhase { matching, ready };

// The rules, the settings and the last result. A result belongs to one scan; the rules can be
// newer than it while a match runs.
struct RulesState {
  std::uint64_t revision = 0;
  RulesPhase phase = RulesPhase::ready;
  std::shared_ptr<const rules::RuleSet> rules;
  std::vector<rules::LoadError> errors;
  std::optional<rules::LoadError> settings_error;
  rules::Settings settings;
  std::shared_ptr<const rules::Index> index;
  // The named places of `index`; null with it, or when the index was made without them.
  std::shared_ptr<const rules::Entities> entities;
  std::uint64_t index_scan = 0;
  std::uint64_t match_ms = 0;
  std::uint64_t naming_ms = 0;  // naming and probes of the named places, after the match

  // The last result for this tree remains useful while a new match is running.
  [[nodiscard]] const rules::Index* index_for(std::uint64_t scan_id) const {
    return index_scan == scan_id ? index.get() : nullptr;
  }

  // The index is a match of this scan with the current rules and settings; after any change it
  // is not until the next match ends.
  [[nodiscard]] bool matched(std::uint64_t scan_id) const {
    return index_for(scan_id) && index->rule_set() == rules;
  }
};

struct RulesSummary {
  std::uint64_t revision = 0;
  RulesPhase phase = RulesPhase::ready;
  std::uint64_t errors = 0;
};

enum class RulesError { not_found, write_failed };

struct RulesRefusal {
  RulesError error = RulesError::not_found;
  std::string message;
};

// The shape of the last scan that the server keeps for the pale map of its first scan.
struct ShapeSummary {
  std::uint64_t finished_unix_ms = 0;
  bool named = false;  // the guided pass has ended
};

// The shape laid out in a box; ids are block indexes, not nodes.
struct ShapeMap {
  std::uint64_t finished_unix_ms = 0;
  std::vector<store::ShapeRect> rects;
  std::vector<std::pair<std::uint32_t, std::string>> labels;
};

// One item of the live map: a folder or a file of the top two levels of a running scan. Ids stay
// for the scan and are no node ids: with a tree before, the index of its block in the shape.
// One cell of the live map: a folder, a file or the rest of a folder, at any depth.
struct LiveItem {
  std::int64_t id = 0;      // below -1: the rest of the folder -2 - id
  std::int64_t parent = 0;  // 0 for a top cell
  std::uint8_t kind = 1;    // 0 file, 1 folder, 2 rest
  std::uint64_t size = 0;
  std::uint64_t counted = 0;  // bytes the walk found below it so far
  std::uint8_t state = 0;     // 0 not reached, 1 its listing is read, 2 all of it is read
  std::uint64_t count = 0;    // entries: of the quick pass, else of its own listing
  int group = -1;
  std::string name;  // top cells only
};

struct ScanMap {
  std::uint64_t revision = 0;
  bool final = false;
  bool before = false;                 // the cells come from a tree before (a shape)
  std::optional<std::uint64_t> total;  // the size of the whole scan when known before the end
  std::vector<LiveItem> cells;         // a parent before its children
};

// too_large: past the most entries of one inner map; busy: as many inner maps as allowed are
// being laid out.
enum class FolderRefusal { no_map, not_read, too_large, busy };

struct FolderMap {
  std::int64_t id = 0;
  double width = 0;
  double height = 0;
  std::vector<query::MapRect> rects;  // node ids are local to this inner map
};

struct Status {
  ScanState state = ScanState::scanning;
  std::string root_path;
  std::string_view system;
  std::shared_ptr<const ReadyScan> ready;
  std::optional<Progress> scanning;
  std::optional<std::string> error;
  bool cancelled = false;        // the last scan was stopped; a tree is of the scan before
  std::optional<Volume> volume;  // only with a ready tree
  bool reveal_enabled = true;
  bool delete_enabled = false;
  bool review_enabled = false;
  DeleteState delete_state = DeleteState::idle;
  std::optional<SetSummary> set;  // only with review on
  DeleteState set_delete_state = DeleteState::idle;
  std::optional<RulesSummary> rules;
  std::optional<ShapeSummary> shape;
  bool last_scan_saved = false;
};

// What the handlers need from the rest of the server: scan state and the actions.
class Backend {
 public:
  virtual ~Backend() = default;

  [[nodiscard]] virtual Status status() const = 0;
  [[nodiscard]] virtual std::shared_ptr<const ReadyScan> ready() const = 0;
  virtual RescanStart start_rescan() = 0;
  virtual MountStart start_mount(std::uint64_t, tree::NodeRef) { return MountStart::unsupported; }
  virtual bool forget_cache() { return true; }
  // Labels only for rects of at least label_w x label_h.
  [[nodiscard]] virtual std::optional<ShapeMap> shape_map(double /*width*/, double /*height*/,
                                                          double /*label_w*/,
                                                          double /*label_h*/) const {
    return std::nullopt;
  }
  // The live map of the running scan; nullopt without one.
  [[nodiscard]] virtual std::optional<ScanMap> scan_map() const { return std::nullopt; }
  // The inner map of a read folder of the live map.
  [[nodiscard]] virtual std::expected<FolderMap, FolderRefusal> scan_folder(
      std::int64_t /*id*/, double /*width*/, double /*height*/) const {
    return std::unexpected(FolderRefusal::no_map);
  }
  // Asks the running scan to stop; false when no scan runs.
  virtual bool cancel_scan() { return false; }
  // Shows the path in Finder. false if that failed.
  virtual bool reveal(const std::string& path) = 0;
  // false where the system has no file manager to show a path in (Linux).
  [[nodiscard]] virtual bool reveal_enabled() const { return true; }

  [[nodiscard]] virtual bool delete_enabled() const = 0;
  [[nodiscard]] virtual bool review_enabled() const { return delete_enabled(); }
  // Why the item at the path may not be deleted, whether delete is on or not; nullopt if it may.
  [[nodiscard]] virtual std::optional<std::string> protection(std::string_view path) const = 0;
  // An offer to review ownership. Neither this hint nor the review permits immediate deletion.
  [[nodiscard]] virtual bool can_review_owner(const ReadyScan&, tree::NodeRef) const {
    return false;
  }
  // Checks and starts a delete; the confirmation and the removal run on their own thread.
  [[nodiscard]] virtual std::expected<void, DeleteRefusal> start_delete(std::uint64_t scan_id,
                                                                        tree::NodeRef node,
                                                                        std::uint64_t attempt) = 0;
  [[nodiscard]] virtual DeleteProgress delete_progress() const = 0;

  // The delete set. Each change and the set delete are refused while a delete runs. A backend
  // without review refuses every call. Starting a delete also requires delete permission.
  [[nodiscard]] virtual std::expected<SetView, DeleteRefusal> delete_set(bool /*check*/) const {
    return std::unexpected(off());
  }
  [[nodiscard]] virtual std::expected<SetEditDone, DeleteRefusal> add_to_set(
      std::uint64_t /*scan_id*/, tree::NodeRef /*node*/, std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  [[nodiscard]] virtual std::expected<SetEditDone, DeleteRefusal> mark_drive_folder(
      std::uint64_t /*scan_id*/, tree::NodeRef /*node*/, std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  [[nodiscard]] virtual std::expected<SetEditDone, DeleteRefusal> keep_in_set(
      std::uint64_t /*scan_id*/, tree::NodeRef /*node*/, std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  // Resolve a mask only under the lock for this revision. Entry numbers that are not
  // members are passed over. Both forms are one undoable change.
  [[nodiscard]] virtual std::expected<SetRemoveDone, DeleteRefusal> remove_from_set(
      const removal::SetSelection& /*selection*/, std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  // Drops a kept item by its entry number; gives the new revision.
  [[nodiscard]] virtual std::expected<std::uint64_t, DeleteRefusal> unkeep_in_set(
      std::uint64_t /*entry*/, std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  [[nodiscard]] virtual std::expected<std::uint64_t, DeleteRefusal> clear_set(
      std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  // Puts back the set as it was before its newest change that can be undone, when `revision` is
  // the current one. Changes nothing but the set.
  [[nodiscard]] virtual std::expected<std::uint64_t, DeleteRefusal> undo_set(
      std::uint64_t /*revision*/) {
    return std::unexpected(off());
  }
  [[nodiscard]] virtual std::expected<void, DeleteRefusal> start_set_delete(
      std::uint64_t /*scan_id*/, std::uint64_t /*revision*/, std::uint64_t /*attempt*/) {
    return std::unexpected(off());
  }
  [[nodiscard]] virtual SetDeleteProgress set_delete_progress() const { return {}; }

  // Rules. A backend without them has no state and refuses each change.
  [[nodiscard]] virtual std::shared_ptr<const RulesState> rules_state() const { return nullptr; }
  [[nodiscard]] virtual std::expected<std::uint64_t, RulesRefusal> set_rule_off(
      std::string_view /*rule*/, bool /*off*/) {
    return std::unexpected(no_rules());
  }
  // Reads the files again; gives the new revision.
  virtual std::uint64_t reload_rules() { return 0; }

 private:
  static RulesRefusal no_rules() {
    return RulesRefusal{.error = RulesError::not_found, .message = "this server has no rules"};
  }
  static DeleteRefusal off() {
    return DeleteRefusal{.error = DeleteError::off, .message = "delete is off"};
  }
};

}  // namespace maior::api
