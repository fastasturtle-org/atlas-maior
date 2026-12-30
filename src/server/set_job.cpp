#include "server/set_job.h"

#include <algorithm>
#include <format>
#include <utility>

#include "query/node.h"
#include "removal/delete_set.h"
#include "removal/protection.h"

namespace maior::server {

using api::DeleteState;
using api::MemberState;

std::optional<std::string> unsure_kept(const tree::Tree& tree, tree::NodeRef member,
                                       std::string_view member_path, std::string_view kept_path) {
  if (!removal::plain_path(kept_path) || !removal::is_inside(kept_path, member_path)) {
    return "the excluded item is not a plain path inside its marked item";
  }
  const auto found = query::resolve(tree, kept_path);
  if (!found) return std::nullopt;
  bool inside = false;
  for (tree::NodeRef up = tree.parent(*found); up != tree::kNoNode; up = tree.parent(up)) {
    if (up == member) inside = true;
  }
  if (!inside || tree.path(*found) != kept_path) {
    return "the excluded item has another path in the last scan";
  }
  return std::nullopt;
}

SetDeleteJob::SetDeleteJob(std::shared_ptr<const api::ReadyScan> scan,
                           std::vector<SetJobMember> members,
                           std::vector<os::FileIdentity> protected_ids, std::uint64_t kept,
                           const std::string& home)
    : scan_(std::move(scan)),
      members_(std::move(members)),
      protected_ids_(std::move(protected_ids)),
      home_(home),
      counters_(members_.size()),
      causes_(members_.size()) {
  std::ranges::stable_sort(members_, [](const SetJobMember& a, const SetJobMember& b) {
    if (a.skip.has_value() != b.skip.has_value()) return !a.skip;
    return a.bytes > b.bytes;
  });
  const tree::Tree& tree = *scan_->tree;
  progress_ = api::SetDeleteProgress{.state = DeleteState::confirming, .scan_id = scan_->id};
  question_ = removal::SetQuestion{.kept = kept};
  std::vector<std::string> paths;
  paths.reserve(members_.size());
  for (const SetJobMember& member : members_) {
    const std::string path = tree.path(member.node);
    if (member.skip) {
      progress_.members.push_back(
          api::MemberProgress{.path = path, .state = MemberState::skipped, .reason = member.skip});
      continue;
    }
    paths.push_back(path);
    progress_.total_files += member.files;
    progress_.total_bytes += member.bytes;
    progress_.members.push_back(api::MemberProgress{
        .path = path, .estimate_files = member.files, .estimate_bytes = member.bytes});
    question_.allocated += member.bytes;
    question_.files += member.files;
    if (question_.largest.size() < removal::kSetDialogPaths) {
      question_.largest.push_back({.path = path, .allocated = member.bytes});
    }
  }
  question_.places = paths.size();
  question_.folders = removal::group_folders(paths);
  for (removal::SetFolder& folder : question_.folders) {
    folder.path = removal::with_home(folder.path, home);
  }
}

JobEnd SetDeleteJob::run(removal::Confirmation& confirmation, std::stop_token stop) {
  const removal::Answer answer = confirmation.ask(question_, stop);
  if (stop.stop_requested()) return JobEnd::stopped;
  if (answer != removal::Answer::remove) {
    end(DeleteState::cancelled);
    return JobEnd::cancelled;
  }
  {
    const std::lock_guard lock(mutex_);
    progress_.state = DeleteState::removing;
  }
  for (std::size_t i = 0; i < members_.size(); ++i) {
    if (members_[i].skip) continue;
    if (stop.stop_requested()) {
      for (std::size_t rest = i; rest < members_.size(); ++rest) {
        if (!members_[rest].skip) set_member(rest, MemberState::not_reached);
      }
      return JobEnd::stopped;
    }
    remove_member(i, stop);
  }
  const std::lock_guard lock(mutex_);
  progress_.current.reset();
  return JobEnd::removed;
}

void SetDeleteJob::remove_member(std::size_t index, std::stop_token stop) {
  {
    const std::lock_guard lock(mutex_);
    progress_.current = index;
    progress_.members[index].state = MemberState::removing;
  }
  const SetJobMember& member = members_[index];
  // The dialog has just approved this exact list. Recheck the reviewed
  // folder against the saved owner and identity before touching its contents.
  auto target = member.drive_review
                    ? removal::open_reviewed_target(member.item, {member.item.root, home_},
                                                    *member.drive_review, true)
                    : removal::open_target(member.item, protected_ids_);
  if (!target) {
    set_member(index, MemberState::skipped, std::move(target.error().message));
    return;
  }
  // A kept item renamed, replaced or gone since the scan: the names would not hold it.
  if (auto kept = removal::check_kept(*target, member.kept_items); !kept) {
    set_member(index, MemberState::skipped,
               std::format("{}; nothing of this item was removed", kept.error().message));
    return;
  }
  const removal::KeepTree* keep = member.keep.children.empty() ? nullptr : &member.keep;
  removal::RemoveReport report = removal::remove_target(
      *target, counters_[index], [](std::string_view) {}, std::move(stop), keep);
  const std::lock_guard lock(mutex_);
  api::MemberProgress& shown = progress_.members[index];
  shown.errors = report.errors;
  shown.denied = report.denied;
  shown.locked = report.locked;
  causes_[index] = removal::causes(report);
  shown.messages = std::move(report.messages);
  progress_.errors += report.errors;
  progress_.denied += report.denied;
  progress_.locked += report.locked;
  if (report.stopped) {
    shown.state = MemberState::failed;
    shown.reason = "stopped before the end";
  } else {
    shown.state = report.errors > 0 ? MemberState::failed : MemberState::removed;
  }
}

void SetDeleteJob::set_member(std::size_t index, MemberState state,
                              std::optional<std::string> reason) {
  const std::lock_guard lock(mutex_);
  progress_.members[index].state = state;
  progress_.members[index].reason = std::move(reason);
}

std::vector<tree::Cut> SetDeleteJob::clean_cuts() const {
  const std::lock_guard lock(mutex_);
  std::vector<tree::Cut> cuts;
  for (std::size_t i = 0; i < members_.size(); ++i) {
    if (progress_.members[i].state == MemberState::removed) {
      cuts.push_back(tree::Cut{.node = members_[i].node, .kept = members_[i].kept});
    }
  }
  return cuts;
}

std::vector<std::string> SetDeleteJob::removed_paths() const {
  const std::lock_guard lock(mutex_);
  std::vector<std::string> paths;
  for (const api::MemberProgress& member : progress_.members) {
    if (member.state == MemberState::removed) paths.push_back(member.path);
  }
  return paths;
}

std::uint64_t SetDeleteJob::errors() const {
  const std::lock_guard lock(mutex_);
  return progress_.errors;
}

void SetDeleteJob::finish_done(std::uint64_t new_scan_id) {
  {
    const std::lock_guard lock(mutex_);
    progress_.new_scan_id = new_scan_id;
  }
  end(DeleteState::done);
}

void SetDeleteJob::finish_failed(bool rescan, std::optional<std::string> problem) {
  {
    const std::lock_guard lock(mutex_);
    progress_.rescan = rescan;
    if (problem) progress_.problem = std::move(problem);
  }
  end(DeleteState::failed);
}

std::vector<DeleteLogLine> SetDeleteJob::take_log_lines(std::string_view ended_early) {
  const std::lock_guard lock(mutex_);
  if (logged_ || progress_.state != DeleteState::removing) return {};
  logged_ = true;
  std::vector<DeleteLogLine> lines;
  const std::size_t places = progress_.members.size();
  for (std::size_t i = 0; i < places; ++i) {
    const api::MemberProgress& member = progress_.members[i];
    DeleteLogLine line{.path = member.path,
                       .bytes = counters_[i].bytes.load(std::memory_order_relaxed),
                       .files = counters_[i].files.load(std::memory_order_relaxed),
                       .set_places = places};
    switch (member.state) {
      case MemberState::removed:
        line.result = "done";
        break;
      case MemberState::failed:
      case MemberState::removing:
        line.result = partial_result(member.reason ? *member.reason : ended_early, member.errors,
                                     line.files, member.estimate_files, causes_[i]);
        break;
      case MemberState::skipped:
        line.result = "skipped: " + member.reason.value_or("");
        break;
      case MemberState::not_reached:
      case MemberState::waiting:
        line.result = ended_early.empty() ? std::string("skipped: not reached")
                                          : std::format("skipped: not reached; {}", ended_early);
        break;
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

void SetDeleteJob::set_log_error(std::string message) {
  const std::lock_guard lock(mutex_);
  progress_.log_error = std::move(message);
}

bool SetDeleteJob::removal_started() const {
  const std::lock_guard lock(mutex_);
  return progress_.state == DeleteState::removing;
}

void SetDeleteJob::release() {
  scan_.reset();
  members_.clear();
}

DeleteState SetDeleteJob::state() const {
  const std::lock_guard lock(mutex_);
  return progress_.state;
}

api::SetDeleteProgress SetDeleteJob::progress() const {
  const std::lock_guard lock(mutex_);
  api::SetDeleteProgress copy = progress_;
  for (std::size_t i = 0; i < copy.members.size(); ++i) {
    copy.members[i].removed_files = counters_[i].files.load(std::memory_order_relaxed);
    copy.members[i].removed_bytes = counters_[i].bytes.load(std::memory_order_relaxed);
  }
  const auto until = ended_.value_or(std::chrono::steady_clock::now());
  copy.elapsed_ms = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(until - started_).count());
  return copy;
}

void SetDeleteJob::end(DeleteState state) {
  const std::lock_guard lock(mutex_);
  progress_.state = state;
  progress_.current.reset();
  ended_ = std::chrono::steady_clock::now();
}

}  // namespace maior::server
