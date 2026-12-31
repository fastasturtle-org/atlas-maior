#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "api/backend.h"
#include "removal/confirmation.h"
#include "removal/delete_set.h"
#include "removal/protection.h"
#include "scan/scan.h"
#include "server/delete_job.h"
#include "server/last_scan.h"
#include "server/live_map.h"
#include "server/rule_work.h"
#include "server/scan_estimate.h"
#include "server/set_job.h"
#include "server/set_store.h"
#include "tree/tree.h"
#include "util/function_ref.h"
#include "util/worker.h"

namespace maior::server {

struct ScanOutcome {
  tree::Tree tree;
  std::uint64_t errors = 0;
  std::vector<tree::NodeRef> not_entered;  // sorted
  bool mft = false;
  std::string fallback;
  std::optional<std::uint64_t> denied;
  bool shared_clones = false;
  std::vector<api::ReadError> read_errors;
  std::vector<api::CrossedMount> crossed_mounts;
  std::vector<api::MountIdentity> skipped_mounts;
  std::optional<CrossPoint> added_mount;
};

// Ends soon after a stop request, with an error.
using ScanFunction = std::function<std::expected<ScanOutcome, std::string>(
    const std::string&, ScanProgress&, std::stop_token)>;
using RevealFunction = std::function<bool(const std::string&)>;
using VolumeFunction = std::function<std::optional<api::Volume>(const std::string&)>;

// Present only with --allow-delete.
struct DeleteOptions {
  std::shared_ptr<removal::Confirmation> confirmation;
  std::string home;
  std::pmr::memory_resource* memory = std::pmr::get_default_resource();  // for updated trees
  std::optional<std::filesystem::path> set_file;  // the delete set lives only in memory without it
  std::optional<std::filesystem::path> log_file;  // one line per place a delete reached
  bool remote_confirmation = false;
};

// The state of the server: the ready tree, the scan that runs, its progress, the delete set, the
// last delete. One scan or one delete at a time, each on its own thread. Knows nothing of HTTP,
// the command line or the process lifetime.
class Service final : public api::Backend {
 public:
  Service(std::string root_path, ScanFunction scan, RevealFunction reveal,
          VolumeFunction volume = nullptr, std::optional<DeleteOptions> deletion = std::nullopt,
          EstimateSources estimates = {}, std::optional<RuleSources> rules = std::nullopt,
          std::optional<CacheOptions> cache = std::nullopt, bool agent_review_enabled = false,
          WorkerLauncher launch = {});
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;
  // Stops a delete (a dialog gets cancel, a removal stops between two items) and a scan, then
  // waits for them to end.
  ~Service() override;

  [[nodiscard]] api::Status status() const override;
  [[nodiscard]] std::shared_ptr<const api::ReadyScan> ready() const override;
  // The first scan has no request to reply to. Report a launch error in the first status instead.
  void start_initial_scan();
  api::RescanStart start_rescan() override;
  api::MountStart start_mount(std::uint64_t scan_id, tree::NodeRef node) override;
  bool forget_cache() override;
  [[nodiscard]] std::optional<api::ShapeMap> shape_map(double width, double height, double label_w,
                                                       double label_h) const override;
  [[nodiscard]] std::optional<api::ScanMap> scan_map() const override;
  [[nodiscard]] std::expected<api::FolderMap, api::FolderRefusal> scan_folder(
      std::int64_t id, double width, double height) const override;
  bool cancel_scan() override;
  bool reveal(const std::string& path) override;
  [[nodiscard]] bool reveal_enabled() const override { return static_cast<bool>(reveal_); }

  [[nodiscard]] bool delete_enabled() const override { return deletion_.has_value(); }
  [[nodiscard]] bool agent_review_enabled() const { return agent_root_.has_value(); }
  [[nodiscard]] bool review_enabled() const override {
    return delete_enabled() || agent_review_enabled();
  }
  [[nodiscard]] std::optional<std::string> protection(std::string_view path) const override;
  [[nodiscard]] bool can_review_owner(const api::ReadyScan& scan,
                                      tree::NodeRef node) const override;
  [[nodiscard]] std::expected<void, api::DeleteRefusal> start_delete(
      std::uint64_t scan_id, tree::NodeRef node, std::uint64_t attempt = 0) override;
  [[nodiscard]] api::DeleteProgress delete_progress() const override;

  [[nodiscard]] std::expected<api::SetView, api::DeleteRefusal> delete_set(
      bool check) const override;
  [[nodiscard]] std::expected<api::SetEditDone, api::DeleteRefusal> add_to_set(
      std::uint64_t scan_id, tree::NodeRef node, std::uint64_t expected) override;
  [[nodiscard]] std::expected<api::SetEditDone, api::DeleteRefusal> mark_drive_folder(
      std::uint64_t scan_id, tree::NodeRef node, std::uint64_t expected) override;
  [[nodiscard]] std::expected<api::SetEditDone, api::DeleteRefusal> keep_in_set(
      std::uint64_t scan_id, tree::NodeRef node, std::uint64_t expected) override;
  [[nodiscard]] std::expected<api::SetRemoveDone, api::DeleteRefusal> remove_from_set(
      const removal::SetSelection& selection, std::uint64_t expected) override;
  [[nodiscard]] std::expected<std::uint64_t, api::DeleteRefusal> unkeep_in_set(
      std::uint64_t entry, std::uint64_t expected) override;
  [[nodiscard]] std::expected<std::uint64_t, api::DeleteRefusal> clear_set(
      std::uint64_t expected) override;
  [[nodiscard]] std::expected<std::uint64_t, api::DeleteRefusal> undo_set(
      std::uint64_t revision) override;
  [[nodiscard]] std::expected<void, api::DeleteRefusal> start_set_delete(
      std::uint64_t scan_id, std::uint64_t revision, std::uint64_t attempt = 0) override;
  [[nodiscard]] api::SetDeleteProgress set_delete_progress() const override;

  [[nodiscard]] std::shared_ptr<const api::RulesState> rules_state() const override;
  [[nodiscard]] std::expected<std::uint64_t, api::RulesRefusal> set_rule_off(std::string_view rule,
                                                                             bool off) override;
  std::uint64_t reload_rules() override;

  // No scan, no delete and no save of the shape runs.
  void wait_until_idle() const;
  // No rule match runs or waits.
  void wait_rules_idle() const;

 private:
  friend std::string agent_review(Service&, std::string_view);
  friend struct MarkCommitTest;
  static std::optional<os::FileIdentity> agent_root_identity(std::string_view root);
  [[nodiscard]] api::Status scan_status() const;
  void start_scan_locked(std::optional<api::ScanningMount> mount = {});
  [[nodiscard]] std::optional<api::ExpectedItems> estimate() const;
  // No exception leaves the scan thread: one fails the scan.
  void run_scan(std::uint64_t id, std::shared_ptr<ScanProgress> progress,
                std::chrono::steady_clock::time_point started, std::stop_token stop);
  void scan_steps(std::uint64_t id, std::shared_ptr<ScanProgress> progress,
                  std::chrono::steady_clock::time_point started, std::stop_token stop);
  void end_scan_failed(std::string_view what);
  void name_shape(const std::shared_ptr<const store::Shape>& shape, std::stop_token stop);
  // The live map of a scan that starts now: of the tree before, or of the shape of the last scan.
  [[nodiscard]] std::shared_ptr<LiveMap> start_live_map(ScanProgress& progress);
  [[nodiscard]] std::optional<std::uint64_t> known_total() const;
  // A rescan (each has a live map, from its start): the tree before is only a picture until the
  // new one is ready.
  [[nodiscard]] bool rescan_locked() const { return scanning_ && ready_ != nullptr; }
  void save_shape(std::uint64_t id, const std::shared_ptr<const api::ReadyScan>& scan,
                  bool persist);
  [[nodiscard]] std::expected<std::shared_ptr<DeleteJob>, api::DeleteRefusal> prepare_delete(
      std::shared_ptr<const api::ReadyScan> scan, tree::NodeRef node) const;
  void run_delete(const std::shared_ptr<DeleteJob>& job, std::stop_token stop);
  void end_delete(bool rescan, FunctionRef<void(bool)> finish = [](bool) {});
  [[nodiscard]] std::uint64_t install(const api::ReadyScan& old, tree::Pruned pruned);

  // An edit owns the draft and keeps the scan used to check its paths alive until commit.
  struct MarkTarget {
    std::uint64_t scan_id;
    tree::NodeRef node;
  };
  class MarkEdit {
   public:
    [[nodiscard]] const api::ReadyScan* scan() const { return scan_.get(); }
    [[nodiscard]] removal::DeleteSet& set() { return access_.set(); }

   private:
    friend class Service;
    explicit MarkEdit(SetStore& store) : access_(store.lock()) {}
    SetStore::Access access_;
    std::shared_ptr<const api::ReadyScan> scan_;
  };
  enum class MarkWrite { change, unchanged, clear_empty, undo };
  [[nodiscard]] std::optional<api::DeleteRefusal> mark_refusal_locked() const;
  [[nodiscard]] std::expected<MarkEdit, api::DeleteRefusal> begin_marks(
      std::uint64_t revision, std::optional<MarkTarget> target = std::nullopt);
  [[nodiscard]] SetStore::Written commit_marks(MarkEdit& edit, MarkWrite write = MarkWrite::change);
  // Only an explicit mark of the replacement itself in the map can resume a paused entry.
  static bool overlaps_paused(const api::ReadyScan& scan, const removal::DeleteSet& set,
                              std::string_view path, std::optional<tree::NodeRef> self);
  enum class MarkIntent { ordinary, reviewed_owner };
  [[nodiscard]] std::expected<api::SetEditDone, api::DeleteRefusal> mark(std::uint64_t scan_id,
                                                                         tree::NodeRef node,
                                                                         std::uint64_t expected,
                                                                         MarkIntent intent);
  [[nodiscard]] std::optional<os::DriveReview> owner_review(const api::ReadyScan& scan,
                                                            tree::NodeRef node) const;
  [[nodiscard]] std::optional<api::DeleteRefusal> addable(
      const tree::Tree& tree, tree::NodeRef node,
      std::span<const os::FileIdentity> protected_ids) const;
  [[nodiscard]] std::expected<std::shared_ptr<SetDeleteJob>, api::DeleteRefusal> prepare_set_delete(
      std::shared_ptr<const api::ReadyScan> scan,
      const std::vector<removal::SetMember>& members) const;
  void run_set_delete(const std::shared_ptr<SetDeleteJob>& job, std::stop_token stop);
  // Removal errors or an exception after removal began call for a full scan.
  template <class Job>
  void end_failed(Job& job, std::optional<std::string_view> exception = std::nullopt);
  // A log that cannot be written fails nothing: the job result tells it.
  template <class Job>
  void log_removal(Job& job, std::string_view ended_early);
  template <class Job, class Target>
  std::expected<void, api::DeleteRefusal> start_job(
      std::uint64_t scan_id, std::uint64_t attempt, Target target, std::shared_ptr<Job>& current,
      std::uint64_t& current_attempt,
      void (Service::*run)(const std::shared_ptr<Job>&, std::stop_token));

  const std::string root_path_;
  const ScanFunction scan_;
  const RevealFunction reveal_;
  const VolumeFunction volume_;
  const std::optional<DeleteOptions> deletion_;
  const std::optional<os::FileIdentity> agent_root_;
  const removal::Places places_;
  const EstimateSources estimates_;
  const WorkerLauncher launch_;
  LastScan cache_;

  // Lock order: SetStore, publication_, mutex_. Only starting a scan and committing a draft
  // contend for publication_. Status skips it, and disk I/O never holds the service mutex.
  std::mutex publication_;
  mutable std::mutex mutex_;
  mutable std::condition_variable idle_;
  std::shared_ptr<const api::ReadyScan> ready_;
  // The shape of the last scan until the first tree is ready, and its names once the guided pass
  // has ended.
  std::shared_ptr<const store::Shape> shape_;
  std::shared_ptr<const std::vector<std::string>> shape_names_;
  // While a scan runs with a live map. Its own lock is taken after mutex_, never before it.
  std::shared_ptr<LiveMap> live_;
  bool scanning_ = false;
  bool scan_committed_ = false;  // stop can no longer change this scan's outcome
  std::optional<std::string> error_;
  bool cancelled_ = false;
  std::uint64_t next_id_ = 1;
  std::shared_ptr<ScanProgress> progress_;
  std::chrono::steady_clock::time_point started_;
  std::optional<api::ExpectedItems> expected_;
  std::optional<api::ScanningMount> mount_;
  std::vector<CrossPoint> added_mounts_;
  std::jthread thread_;
  bool deleting_ = false;
  std::shared_ptr<DeleteJob> job_;         // the last one
  std::shared_ptr<SetDeleteJob> set_job_;  // the last one
  std::uint64_t job_attempt_ = 0;
  std::uint64_t set_job_attempt_ = 0;
  std::jthread delete_thread_;

  mutable SetStore set_;

  // Near the end, so its thread stops before the rest goes.
  std::unique_ptr<RuleWork> rules_;
  // The guided pass of the first scan: the destructor, a rescan and a stop end it. Its thread is
  // joined first.
  std::stop_source guided_stop_;
  std::jthread guided_;
  // The save of the shape after a scan; only the scan threads start it, one after the other.
  mutable std::mutex save_mutex_;
  mutable std::condition_variable saved_;
  bool saving_ = false;
  // The ready tree as a shape, for the live map of a rescan. Made beside the save, under
  // save_mutex_.
  std::shared_ptr<const store::Shape> rescan_shape_;
  std::jthread saver_;
};

}  // namespace maior::server
