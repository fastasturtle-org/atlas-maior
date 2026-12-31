#include "server/delete_job.h"

#include <format>
#include <utility>

namespace maior::server {

using api::DeleteState;

DeleteJob::DeleteJob(std::shared_ptr<const api::ReadyScan> scan, tree::NodeRef node,
                     removal::Target target, removal::TreeItem item)
    : scan_(std::move(scan)), node_(node), target_(std::move(target)), item_(std::move(item)) {
  const tree::Tree& tree = *scan_->tree;
  progress_ = api::DeleteProgress{
      .state = DeleteState::confirming,
      .scan_id = scan_->id,
      .node = node,
      .path = tree.path(node),
      .total_files = tree.files(node),
      .total_bytes = tree.allocated(node),
  };
}

JobEnd DeleteJob::run(removal::Confirmation& confirmation, std::stop_token stop) {
  const tree::Tree& tree = *scan_->tree;
  const removal::Question question{.path = tree.path(node_),
                                   .dir = tree.is_dir(node_),
                                   .allocated = tree.allocated(node_),
                                   .files = tree.files(node_)};
  const removal::Answer answer = confirmation.ask(question, stop);
  if (stop.stop_requested()) return JobEnd::stopped;
  if (answer != removal::Answer::remove) {
    end(DeleteState::cancelled);
    return JobEnd::cancelled;
  }
  if (const auto same = removal::still_same(*target_, item_); !same) {
    // The service publishes the terminal state after it logs the skipped item.
    const std::lock_guard lock(mutex_);
    progress_.problem = same.error().message + "; nothing was removed";
    return JobEnd::failed;
  }
  set_state(DeleteState::removing);
  removal::RemoveReport report = removal::remove_target(
      *target_, counters_,
      [this](std::string_view name) {
        const std::lock_guard lock(mutex_);
        progress_.current.assign(name);
      },
      stop);
  const std::lock_guard lock(mutex_);
  progress_.current.clear();
  progress_.errors = report.errors;
  progress_.denied = report.denied;
  progress_.locked = report.locked;
  causes_ = removal::causes(report);
  progress_.messages = std::move(report.messages);
  return report.stopped ? JobEnd::stopped : JobEnd::removed;
}

std::uint64_t DeleteJob::errors() const {
  const std::lock_guard lock(mutex_);
  return progress_.errors;
}

void DeleteJob::finish_done(std::uint64_t new_scan_id, tree::NodeRef parent) {
  {
    const std::lock_guard lock(mutex_);
    progress_.new_scan_id = new_scan_id;
    progress_.parent = parent;
  }
  end(DeleteState::done);
}

void DeleteJob::finish_failed(bool rescan, std::optional<std::string> problem) {
  {
    const std::lock_guard lock(mutex_);
    progress_.rescan = rescan;
    if (problem) progress_.problem = std::move(problem);
  }
  end(DeleteState::failed);
}

std::string partial_result(std::string_view ended_early, std::uint64_t errors, std::uint64_t files,
                           std::uint64_t expected, std::string_view causes) {
  std::string text = std::format("partial: {}{}{} of {} files removed, errors: {}", ended_early,
                                 ended_early.empty() ? "" : "; ", files, expected, errors);
  if (!causes.empty()) text += std::format(" ({})", causes);
  return text;
}

std::vector<DeleteLogLine> DeleteJob::take_log_lines(std::string_view ended_early) {
  const std::lock_guard lock(mutex_);
  if (logged_) return {};
  logged_ = true;
  DeleteLogLine line{.path = progress_.path,
                     .bytes = counters_.bytes.load(std::memory_order_relaxed),
                     .files = counters_.files.load(std::memory_order_relaxed)};
  if (progress_.state == DeleteState::removing) {
    line.result = progress_.errors == 0 && ended_early.empty()
                      ? "done"
                      : partial_result(ended_early, progress_.errors, line.files,
                                       progress_.total_files, causes_);
  } else if (progress_.problem) {
    line.result = "skipped: " + *progress_.problem;
  } else {
    return {};
  }
  return {std::move(line)};
}

void DeleteJob::set_log_error(std::string message) {
  const std::lock_guard lock(mutex_);
  progress_.log_error = std::move(message);
}

bool DeleteJob::removal_started() const {
  const std::lock_guard lock(mutex_);
  return progress_.state == api::DeleteState::removing;
}

void DeleteJob::release() {
  scan_.reset();
  target_.reset();
  item_ = {};
}

DeleteState DeleteJob::state() const {
  const std::lock_guard lock(mutex_);
  return progress_.state;
}

api::DeleteProgress DeleteJob::progress() const {
  const std::lock_guard lock(mutex_);
  api::DeleteProgress copy = progress_;
  copy.removed_files = counters_.files.load(std::memory_order_relaxed);
  copy.removed_bytes = counters_.bytes.load(std::memory_order_relaxed);
  const auto until = ended_.value_or(std::chrono::steady_clock::now());
  copy.elapsed_ms = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(until - started_).count());
  return copy;
}

void DeleteJob::set_state(DeleteState state) {
  const std::lock_guard lock(mutex_);
  progress_.state = state;
}

void DeleteJob::end(DeleteState state) {
  const std::lock_guard lock(mutex_);
  progress_.state = state;
  ended_ = std::chrono::steady_clock::now();
}

}  // namespace maior::server
