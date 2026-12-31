#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "api/backend.h"
#include "removal/delete_set.h"
#include "server/set_file.h"

namespace maior::server {

// The delete set of one scan root, its revision, its file and, in memory only, the states before
// its last changes for undo. Knows nothing of trees or the disk checks: the caller checks a place
// before it adds it.
class SetStore {
 public:
  // Why a place may not be in the set, or nullopt.
  using Refuse = std::function<std::optional<std::string>(
      std::string_view path, const std::optional<os::DriveReview>& drive_review)>;

  // Loads the set of `root` from `file`; without a file the set lives only in memory. A member
  // whose path or kept paths are not plain, that is the root or outside it, with a kept path
  // outside it, or that `refuse` refuses, is left out with a warning: the page and the delete
  // only see tree paths.
  SetStore(std::optional<std::filesystem::path> file, std::string root,
           const Refuse& refuse = nullptr);

  using Written = std::expected<std::uint64_t, api::DeleteRefusal>;

  // Edits are made on a draft. Only a successful commit publishes it and advances Undo.
  class Access {
   public:
    [[nodiscard]] std::optional<api::DeleteRefusal> check(std::uint64_t revision) const;
    [[nodiscard]] removal::DeleteSet& set();
    [[nodiscard]] std::uint64_t revision() const { return store_.published_.revision; }
    [[nodiscard]] Written commit(bool remember = true);
    [[nodiscard]] Written undo();
    // Keep the reservation local until there is a worker to release it.
    [[nodiscard]] std::expected<Fd, api::DeleteRefusal> reserve_delete() const;
    void hold_delete(Fd reservation) noexcept;
    void drop_undo() { store_.undo_.clear(); }
    [[nodiscard]] std::size_t undo_steps() const { return store_.undo_.size(); }

   private:
    friend class SetStore;
    explicit Access(SetStore& store);
    [[nodiscard]] Written write(bool restoring = false);

    SetStore& store_;
    std::unique_lock<std::mutex> lock_;
    std::optional<api::DeleteRefusal> error_;
    std::optional<removal::DeleteSet> draft_;
  };
  [[nodiscard]] Access lock() { return Access(*this); }

  // A copy of the members with their revision and the warnings of the load.
  struct Copy {
    std::vector<removal::SetMember> members;
    std::uint64_t revision = 0;
    std::vector<std::string> warnings;
  };
  [[nodiscard]] std::expected<Copy, api::DeleteRefusal> copy();

  // A status request need not wait for a local file write.
  [[nodiscard]] api::SetSummary summary();

  // Drops the members and kept items at or inside the paths; a drop also drops the undo steps.
  void forget(const std::vector<std::string>& paths);
  void release_delete();

  static constexpr std::size_t kUndoSteps = 20;

 private:
  const std::optional<std::filesystem::path> file_;
  const std::string root_;
  const Refuse refuse_;
  std::mutex mutex_;
  [[nodiscard]] std::optional<api::DeleteRefusal> refresh();
  SavedSet saved_;
  Fd reservation_;
  removal::DeleteSet set_;
  // Writers hold mutex_ and briefly take summary_mutex_ to publish both fields together.
  // A status reader can take the previous pair during the entire disk write.
  std::mutex summary_mutex_;
  api::SetSummary published_;
  std::uint64_t publish();
  // Members of the file that the load left out, and why; until the first change of the set.
  std::vector<std::string> warnings_;
  std::deque<std::vector<removal::SetMember>> undo_;  // oldest first
};

}  // namespace maior::server
