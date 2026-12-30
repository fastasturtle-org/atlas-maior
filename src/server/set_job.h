#pragma once

#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "api/backend.h"
#include "removal/confirmation.h"
#include "removal/remove.h"
#include "removal/target.h"
#include "server/delete_job.h"
#include "tree/tree.h"
#include "util/drive_review.h"

namespace maior::server {

// One member of a set delete, as the tree had it when the delete started.
struct SetJobMember {
  tree::NodeRef node;
  removal::TreeItem item;
  std::vector<tree::NodeRef> kept;            // in the tree
  removal::KeepTree keep;                     // all kept paths, also those that are gone
  std::vector<removal::TreeItem> kept_items;  // the kept nodes, names below the member
  std::uint64_t files = 0;                    // without the kept items
  std::uint64_t bytes = 0;
  std::optional<std::string> skip;  // the delete skips it whole, for this reason
  std::optional<os::DriveReview> drive_review;
};

// Why the delete cannot hold a kept item of a member by its names below the member: its path is
// not a plain path strictly inside the member's, or the tree has it under another path. nullopt
// when it can, also when the item is not in the tree.
[[nodiscard]] std::optional<std::string> unsure_kept(const tree::Tree& tree, tree::NodeRef member,
                                                     std::string_view member_path,
                                                     std::string_view kept_path);

// The delete of a whole set: one question, then each member checked on disk right before its
// removal. A member that fails the check is skipped; the others go on. A member with skip is
// left out of the question and reported as skipped.
class SetDeleteJob {
 public:
  SetDeleteJob(std::shared_ptr<const api::ReadyScan> scan, std::vector<SetJobMember> members,
               std::vector<os::FileIdentity> protected_ids, std::uint64_t kept,
               const std::string& home);

  [[nodiscard]] const api::ReadyScan& scan() const { return *scan_; }
  [[nodiscard]] const removal::SetQuestion& question() const { return question_; }

  // removed once the removal has started, even if every member was skipped.
  [[nodiscard]] JobEnd run(removal::Confirmation& confirmation, std::stop_token stop);

  // Members that went without an error, as cuts of the tree.
  [[nodiscard]] std::vector<tree::Cut> clean_cuts() const;
  // Paths of the members whose removal ran, with or without errors.
  [[nodiscard]] std::vector<std::string> removed_paths() const;
  [[nodiscard]] std::uint64_t errors() const;

  void finish_done(std::uint64_t new_scan_id);
  void finish_failed(bool rescan, std::optional<std::string> problem = std::nullopt);
  // One line of the delete log per place, once, before the job ends; none when the removal did
  // not start. ended_early says why the removal stopped before its end.
  [[nodiscard]] std::vector<DeleteLogLine> take_log_lines(std::string_view ended_early);
  void set_log_error(std::string message);
  // Drops the tree and the members; the progress stays. Call it from the thread that ran the job.
  void release();

  [[nodiscard]] api::DeleteState state() const;
  // The removal began: from here a failure leaves the tree out of date.
  [[nodiscard]] bool removal_started() const;
  [[nodiscard]] api::SetDeleteProgress progress() const;

 private:
  void remove_member(std::size_t index, std::stop_token stop);
  void set_member(std::size_t index, api::MemberState state,
                  std::optional<std::string> reason = std::nullopt);
  void end(api::DeleteState state);

  std::shared_ptr<const api::ReadyScan> scan_;
  std::vector<SetJobMember> members_;
  const std::vector<os::FileIdentity> protected_ids_;
  const std::string home_;
  removal::SetQuestion question_;
  std::deque<removal::RemoveCounters> counters_;  // one per member
  const std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();

  mutable std::mutex mutex_;
  api::SetDeleteProgress progress_;
  std::optional<std::chrono::steady_clock::time_point> ended_;
  std::vector<std::string> causes_;  // one per member, removal::causes()
  bool logged_ = false;
};

}  // namespace maior::server
