#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>

#include "api/backend.h"
#include "removal/confirmation.h"
#include "removal/remove.h"
#include "removal/target.h"
#include "server/delete_log.h"

namespace maior::server {

enum class JobEnd { cancelled, failed, removed, stopped };

// One delete after its checks: asks the human, checks the item again, removes it. The service
// runs it on its own thread and reads its progress from others.
class DeleteJob {
 public:
  DeleteJob(std::shared_ptr<const api::ReadyScan> scan, tree::NodeRef node, removal::Target target,
            removal::TreeItem item);

  [[nodiscard]] const api::ReadyScan& scan() const { return *scan_; }
  [[nodiscard]] tree::NodeRef node() const { return node_; }

  // A removal that ends with errors still gives removed: see errors().
  [[nodiscard]] JobEnd run(removal::Confirmation& confirmation, std::stop_token stop);

  [[nodiscard]] std::uint64_t errors() const;
  void finish_done(std::uint64_t new_scan_id, tree::NodeRef parent);
  void finish_failed(bool rescan, std::optional<std::string> problem = std::nullopt);
  // The line of the delete log, once, before the job ends; none when nothing was removed or
  // checked after the dialog. ended_early says why a removal stopped before its end.
  [[nodiscard]] std::vector<DeleteLogLine> take_log_lines(std::string_view ended_early);
  void set_log_error(std::string message);

  // Drops the tree and the open parent folder; the progress stays. Call it from the thread that
  // ran the job, at its end.
  void release();

  [[nodiscard]] api::DeleteState state() const;
  // The removal began: from here a failure leaves the tree out of date.
  [[nodiscard]] bool removal_started() const;
  [[nodiscard]] api::DeleteProgress progress() const;

 private:
  void set_state(api::DeleteState state);
  void end(api::DeleteState state);

  std::shared_ptr<const api::ReadyScan> scan_;
  const tree::NodeRef node_;
  std::optional<removal::Target> target_;
  removal::TreeItem item_;
  const std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
  removal::RemoveCounters counters_;

  mutable std::mutex mutex_;
  api::DeleteProgress progress_;
  std::optional<std::chrono::steady_clock::time_point> ended_;
  std::string causes_;  // of the errors, removal::causes()
  bool logged_ = false;
};

// "partial: [<ended_early>; ]X of Y files removed, errors: N[ (<causes>)]".
[[nodiscard]] std::string partial_result(std::string_view ended_early, std::uint64_t errors,
                                         std::uint64_t files, std::uint64_t expected,
                                         std::string_view causes = {});

}  // namespace maior::server
