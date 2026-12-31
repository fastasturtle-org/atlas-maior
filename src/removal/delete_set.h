#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "removal/set_selection.h"
#include "util/drive_review.h"

namespace maior::removal {

// Entries are numbered for the life of the process, so a client can name one that is not in the
// tree any more without sending a path.
struct KeptPlace {
  std::uint64_t entry = 0;
  std::string path;
};

// Older review lists stored just the path. Do not infer its original kind from today's scan.
enum class MarkKind { unknown, file, folder };

constexpr MarkKind mark_kind(bool dir) { return dir ? MarkKind::folder : MarkKind::file; }

struct SetMember {
  std::uint64_t entry = 0;
  std::string path;
  std::vector<KeptPlace> kept;  // strictly inside the member, none inside another
  std::optional<os::DriveReview> drive_review;
  MarkKind kind = MarkKind::unknown;

  [[nodiscard]] bool matches_kind(bool dir) const {
    return kind == mark_kind(dir) && (dir || kept.empty());
  }
};

enum class SetChange { added, present, inside, full };

struct SetEdit {
  SetChange change = SetChange::added;
  std::size_t absorbed = 0;  // entries that the new one took the place of
};

// Is path strictly inside folder? Both absolute, without a trailing '/'.
[[nodiscard]] bool is_inside(std::string_view path, std::string_view folder);

// The places chosen for a delete, by absolute path. No member is inside another; each kept item
// is inside its member and not inside another kept item. Pure: no disk, no tree.
class DeleteSet {
 public:
  [[nodiscard]] const std::vector<SetMember>& members() const { return members_; }
  [[nodiscard]] bool empty() const { return members_.empty(); }
  [[nodiscard]] std::size_t entries() const;

  // A place inside a member is not added; members inside the place leave, their kept items stay.
  SetEdit add(std::string path, std::optional<os::DriveReview> drive_review = {},
              MarkKind kind = MarkKind::unknown);
  // nullopt: the place is not strictly inside a member.
  std::optional<SetEdit> keep(std::string path);
  bool remove(std::uint64_t entry);
  // nullopt when a positional selection names a different number of members.
  std::optional<std::size_t> remove_selected(const SetSelection& selection);
  bool unkeep(std::uint64_t entry);
  void clear() { members_.clear(); }
  // Puts back members of an earlier state of this set, with their entry numbers.
  void restore(std::vector<SetMember> members) { members_ = std::move(members); }
  // Forgets members and kept items at or inside the path; true if any.
  bool forget(std::string_view path);

  [[nodiscard]] const SetMember* holder(std::string_view path) const;

 private:
  std::uint64_t next_entry_ = 1;
  std::vector<SetMember> members_;
};

}  // namespace maior::removal
