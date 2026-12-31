#include "server/service.h"

#include <algorithm>
#include <format>
#include <system_error>
#include <type_traits>
#include <utility>

#include "query/node.h"
#include "scan/os.h"
#include "server/guided_pass.h"
#include "server/mount_scan.h"
#include "server/scan_tree.h"
#include "server/state_file.h"
#include "store/shape_map.h"
#include "util/path_root.h"
#include "util/utf8.h"

namespace maior::server {
namespace {

// How long the start of a rescan waits for the shape of the scan before.
constexpr std::chrono::milliseconds kShapeWait{1000};

std::uint64_t millis_since(std::chrono::steady_clock::time_point start) {
  const auto elapsed = std::chrono::steady_clock::now() - start;
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

// A tab using a persistent token can outlive the server. Keep scan ids distinct across
// restarts and leave a bit of headroom under JavaScript's largest exact integer.
std::uint64_t first_scan_id() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  const auto ticks = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
  return 1 + (static_cast<std::uint64_t>(ticks) & ((1ULL << 52) - 1));
}

std::uint64_t unix_millis_now() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

std::unexpected<api::DeleteRefusal> refuse(api::DeleteError error, std::string message,
                                           std::uint64_t scan_id = 0) {
  return std::unexpected(
      api::DeleteRefusal{.error = error, .message = std::move(message), .scan_id = scan_id});
}

// Each name is checked relative to the folder that contained it at scan time.
removal::TreeItem tree_item(const std::string& root, const tree::Tree& tree, tree::NodeRef node,
                            tree::NodeRef top = tree::kRoot) {
  removal::TreeItem item{.root = root,
                         .dir = tree.is_dir(node),
                         .logical = tree.logical(node),
                         .modified = tree.modified(node),
                         .folder = tree.folder_identity(node)};
  if (const auto* link = tree.hard_link(node)) {
    item.hard_link = os::FileIdentity{link->dev, link->file_id};
    item.logical = link->logical;
  }
  for (auto child = node; child != top && child != tree::kNoNode;) {
    item.names.emplace_back(tree.name(child));
    child = tree.parent(child);
    item.parents.push_back(tree.folder_identity(child).value_or(os::FileIdentity{}));
  }
  std::ranges::reverse(item.names);
  std::ranges::reverse(item.parents);
  return item;
}

std::unexpected<api::DeleteRefusal> disk_refusal(removal::CheckFailure failure) {
  const bool kept = failure.error == removal::CheckError::protected_item;
  return refuse(kept ? api::DeleteError::protected_item : api::DeleteError::changed,
                std::move(failure.message));
}

std::string mount_refusal(const api::CrossedMount& mount, std::string_view path) {
  if (mount.contains(path)) return "This item is on a mounted volume.";
  return "This folder contains a mounted folder. Choose items on this disk instead.";
}

// Names below top down to the node, which is below it.
std::vector<std::string> names_between(const tree::Tree& tree, tree::NodeRef top,
                                       tree::NodeRef node) {
  std::vector<std::string> names;
  for (tree::NodeRef up = node; up != top && up != tree::kNoNode; up = tree.parent(up)) {
    names.emplace_back(tree.name(up));
  }
  std::ranges::reverse(names);
  return names;
}

// Names below the member down to the kept item, from the paths.
std::vector<std::string> names_below(std::string_view member, std::string_view kept) {
  std::vector<std::string> names;
  std::string_view rest = kept.substr(member.size() + (is_root(member) ? 0 : 1));
  while (!rest.empty()) {
    const std::size_t slash = rest.find('/');
    names.emplace_back(rest.substr(0, slash));
    rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
  }
  return names;
}

// The kept items that count, checked on disk as the delete checks them; the first that fails
// also marks the member, as the delete skips it then.
void check_kept_items(const tree::Tree& tree, api::SetMember& member,
                      const std::vector<tree::NodeRef>& counted, const removal::Target& target) {
  for (api::SetKept& kept : member.kept) {
    if (kept.node == tree::kNoNode || !std::ranges::contains(counted, kept.node)) continue;
    const auto item = tree_item({}, tree, kept.node, member.node);
    auto checked = removal::check_kept(target, std::span(&item, 1));
    if (checked) continue;
    kept.changed = std::move(checked.error().message);
    if (!member.changed) member.changed = kept.changed;
  }
}

api::SetResult result_of(removal::SetChange change, api::SetResult added) {
  switch (change) {
    case removal::SetChange::present:
      return api::SetResult::present;
    case removal::SetChange::inside:
      return api::SetResult::inside;
    case removal::SetChange::added:
    case removal::SetChange::full:
      break;
  }
  return added;
}

// An exception of a scan (no memory, a tree past its limits) fails that scan, not the process.
std::expected<ScanOutcome, std::string> scan_or_error(const ScanFunction& scan,
                                                      const std::string& root,
                                                      ScanProgress& progress,
                                                      std::stop_token stop) {
  try {
    return scan(root, progress, std::move(stop));
  } catch (const std::exception& error) {
    return std::unexpected(std::format("the scan of {} failed: {}", root, error.what()));
  } catch (...) {
    return std::unexpected(std::format("the scan of {} failed: an unknown error", root));
  }
}

}  // namespace

Service::Service(std::string root_path, ScanFunction scan, RevealFunction reveal,
                 VolumeFunction volume, std::optional<DeleteOptions> deletion,
                 EstimateSources estimates, std::optional<RuleSources> rules,
                 std::optional<CacheOptions> cache, bool agent_review_enabled,
                 WorkerLauncher launch)
    : root_path_(std::move(root_path)),
      scan_(std::move(scan)),
      reveal_(std::move(reveal)),
      volume_(std::move(volume)),
      deletion_(std::move(deletion)),
      agent_root_(agent_review_enabled ? agent_root_identity(root_path_) : std::nullopt),
      places_{.root = root_path_,
              .home = deletion_     ? deletion_->home
                      : agent_root_ ? home_folder().value_or("")
                                    : ""},
      estimates_(std::move(estimates)),
      launch_(std::move(launch)),
      cache_(cache),
      next_id_(cache ? first_scan_id() : 1),
      set_(deletion_     ? deletion_->set_file
           : agent_root_ ? default_delete_set_file()
                         : std::nullopt,
           root_path_,
           [this](std::string_view path,
                  const std::optional<os::DriveReview>& reviewed) -> std::optional<std::string> {
             if (reviewed) {
               if (!review_enabled() || (deletion_ && deletion_->remote_confirmation) ||
                   removal::drive_review_at(path, places_) != reviewed)
                 return "the reviewed drive folder or its owner changed";
               return std::nullopt;
             }
             const auto reason = protection(path);
             if (!reason) return std::nullopt;
             return std::format("{} cannot be deleted", *reason);
           }) {
  if (rules) rules_ = std::make_unique<RuleWork>(std::move(*rules));
  if (auto shape = cache_.open(unix_millis_now())) {
    shape_ = std::make_shared<const store::Shape>(std::move(*shape));
  }
}

Service::~Service() {
  guided_stop_.request_stop();
  if (delete_thread_.joinable()) {
    delete_thread_.request_stop();
    delete_thread_.join();
  }
  {
    const std::lock_guard lock(mutex_);
    thread_.request_stop();
  }
  wait_until_idle();
  if (thread_.joinable()) thread_.join();
}

api::Status Service::status() const {
  api::Status status = scan_status();
  if (review_enabled()) status.set = set_.summary();
  if (status.ready && volume_) status.volume = volume_(root_path_);
  std::shared_ptr<LiveMap> live;
  {
    const std::lock_guard lock(mutex_);
    live = live_;
  }
  if (live && status.scanning && !status.scanning->mount)
    status.scanning->map = live->status(std::chrono::steady_clock::now());
  return status;
}

api::Status Service::scan_status() const {
  const std::lock_guard lock(mutex_);
  api::Status status{.root_path = root_path_,
                     .system = os::system_name(),
                     .ready = ready_,
                     .error = error_,
                     .cancelled = cancelled_,
                     .reveal_enabled = static_cast<bool>(reveal_),
                     .delete_enabled = delete_enabled() && !rescan_locked(),
                     .review_enabled = review_enabled() && !rescan_locked(),
                     .delete_state = job_ ? job_->state() : api::DeleteState::idle,
                     .set_delete_state = set_job_ ? set_job_->state() : api::DeleteState::idle};
  if (shape_) {
    status.shape = api::ShapeSummary{.finished_unix_ms = shape_->finished_unix_ms,
                                     .named = shape_names_ != nullptr};
  }
  status.last_scan_saved = added_mounts_.empty() && cache_.saved();
  if (rules_) {
    const auto rules = rules_->state();
    status.rules =
        api::RulesSummary{.revision = rules->revision,
                          .phase = rules->phase,
                          .errors = rules->errors.size() + (rules->settings_error ? 1 : 0)};
  }
  if (scanning_) {
    status.state = api::ScanState::scanning;
    status.scanning = api::Progress{
        .files = progress_->files.load(std::memory_order_relaxed),
        .dirs = progress_->dirs.load(std::memory_order_relaxed),
        .allocated = progress_->allocated.load(std::memory_order_relaxed),
        .elapsed_ms = millis_since(started_),
        .expected = expected_,
        .mount = mount_,
    };
  } else if (error_) {
    status.state = api::ScanState::failed;
  } else if (ready_) {
    status.state = api::ScanState::ready;
  } else {
    // No tree and no error: the first scan was stopped, or has not started yet.
    status.state = cancelled_ ? api::ScanState::cancelled : api::ScanState::scanning;
  }
  return status;
}

std::shared_ptr<const api::ReadyScan> Service::ready() const {
  const std::lock_guard lock(mutex_);
  return ready_;
}

void Service::start_initial_scan() {
  try {
    (void)start_rescan();
  } catch (const std::system_error& error) {
    const std::lock_guard lock(mutex_);
    // A rules reload can fail separately after a successful launch.
    if (scanning_ || ready_) throw;
    error_ = std::format("could not start the first scan: {}", error.what());
  }
}

api::RescanStart Service::start_rescan() {
  {
    const std::lock_guard publication(publication_);
    const std::lock_guard lock(mutex_);
    if (scanning_) return api::RescanStart::scan_running;
    if (deleting_) return api::RescanStart::delete_running;
    // The first scan starts here too: only a pass of a scan before is stopped.
    if (guided_.joinable()) guided_stop_.request_stop();
    start_scan_locked();
  }
  // The owner may have changed rule files: a rescan reads them again.
  if (rules_) rules_->reload();
  return api::RescanStart::started;
}

api::MountStart Service::start_mount(std::uint64_t scan_id, tree::NodeRef node) {
  using api::MountStart;
  const std::lock_guard publication(publication_);
  const std::lock_guard lock(mutex_);
  if (!ready_) return MountStart::not_ready;
  if (scan_id != ready_->id) return MountStart::stale_scan;
  if (scanning_) return MountStart::scan_running;
  if (deleting_) return MountStart::delete_running;
  const auto& tree = *ready_->tree;
  if (!tree.contains(node)) return MountStart::not_found;
  if (!ready_->is_not_entered(node) || node == tree::kRoot || !tree.is_dir(node) ||
      tree.child_count(node) != 0)
    return MountStart::not_mount;
  if (os::system_name() == "Windows") return MountStart::unsupported;
  auto path = tree.path(node);
  if (system_mount(path, os::system_name())) return MountStart::protected_mount;
  if (guided_.joinable()) guided_stop_.request_stop();
  start_scan_locked(api::ScanningMount{node, std::move(path)});
  return MountStart::started;
}

void Service::start_scan_locked(std::optional<api::ScanningMount> mount) {
  // The last scan thread has nothing left to do but return.
  if (thread_.joinable()) thread_.join();
  // The worker needs mutex_ to publish progress. Publish its state only after launch succeeds.
  auto progress = std::make_shared<ScanProgress>();
  progress->added_mounts = added_mounts_;
  const auto started = std::chrono::steady_clock::now();
  thread_ = start_worker(launch_, [this, id = next_id_, progress, started](std::stop_token stop) {
    run_scan(id, progress, started, std::move(stop));
  });
  ++next_id_;
  scanning_ = true;
  scan_committed_ = false;
  cancelled_ = false;
  progress_ = std::move(progress);
  mount_ = std::move(mount);
  if (mount_) error_.reset();
  expected_.reset();
  started_ = started;
}

bool Service::forget_cache() {
  std::uint64_t through;
  {
    const std::lock_guard lock(mutex_);
    through = next_id_ - 1;
    shape_.reset();
    shape_names_.reset();
  }
  return cache_.forget(through);
}

std::optional<api::ShapeMap> Service::shape_map(double width, double height, double label_w,
                                                double label_h) const {
  std::shared_ptr<const store::Shape> shape;
  std::shared_ptr<const std::vector<std::string>> names;
  {
    const std::lock_guard lock(mutex_);
    shape = shape_;
    names = shape_names_;
  }
  if (!shape) return std::nullopt;
  api::ShapeMap map{.finished_unix_ms = shape->finished_unix_ms,
                    .rects = store::lay_out(*shape, width, height)};
  if (names) {
    for (const store::ShapeRect& rect : map.rects) {
      const std::string& name = (*names)[rect.block];
      if (!name.empty() && rect.box.w >= label_w && rect.box.h >= label_h) {
        map.labels.emplace_back(rect.block, name);
      }
    }
  }
  return map;
}

std::optional<api::ScanMap> Service::scan_map() const {
  std::shared_ptr<LiveMap> live;
  {
    const std::lock_guard lock(mutex_);
    live = live_;
  }
  if (!live) return std::nullopt;
  return live->map(std::chrono::steady_clock::now());
}

std::expected<api::FolderMap, api::FolderRefusal> Service::scan_folder(std::int64_t id,
                                                                       double width,
                                                                       double height) const {
  std::shared_ptr<LiveMap> live;
  {
    const std::lock_guard lock(mutex_);
    live = live_;
  }
  if (!live) return std::unexpected(api::FolderRefusal::no_map);
  return live->folder(id, width, height, std::chrono::steady_clock::now());
}

bool Service::cancel_scan() {
  const std::lock_guard lock(mutex_);
  if (!scanning_ || scan_committed_) return false;
  thread_.request_stop();
  guided_stop_.request_stop();
  return true;
}

std::optional<api::ExpectedItems> Service::estimate() const {
  std::optional<SavedScan> last;
  {
    const std::lock_guard lock(mutex_);
    if (ready_) {
      last =
          SavedScan{.root = root_path_, .files = ready_->stats.files, .dirs = ready_->stats.dirs};
    } else if (shape_) {
      // Of the same root, --cross scope and runner: closer than scans.json, which has the root
      // only.
      last = SavedScan{.root = root_path_, .files = shape_->files, .dirs = shape_->dirs};
    }
  }
  if (!last && estimates_.saved_scans) {
    for (SavedScan& saved : load_saved_scans(*estimates_.saved_scans)) {
      if (saved.root == root_path_) {
        last = std::move(saved);
        break;
      }
    }
  }
  return expected_items(root_path_, last, estimates_.nodes);
}

bool Service::reveal(const std::string& path) { return reveal_ && reveal_(path); }

void Service::wait_until_idle() const {
  std::unique_lock lock(mutex_);
  idle_.wait(lock, [this] { return !scanning_ && !deleting_; });
  lock.unlock();
  std::unique_lock save_lock(save_mutex_);
  saved_.wait(save_lock, [this] { return !saving_; });
}

std::optional<std::string> Service::protection(std::string_view path) const {
  auto ownership = removal::Ownership::unknown;
  if (removal::drive_child(path, places_)) {
    const auto volume = os::Dir::open(places_.root);
    if (!volume) return std::string(removal::drive_refusal(os::DriveRefusal::unverified));
    const auto name = path.substr(places_.root.size());
    const auto folder = volume->owned_folder_at(name);
    if (!folder) {
      // Reserved names are refused before the directory check. A file can have one too.
      auto kind = os::Kind::other;
      if (folder.error() == os::DriveRefusal::reserved_name) {
        if (const auto entry = volume->stat_at(std::string(name))) kind = entry->kind;
      }
      return std::string(removal::drive_refusal(folder.error(), kind));
    }
    ownership = removal::Ownership::verified;
  }
  const auto reason = removal::protected_reason(path, places_, ownership);
  if (!reason) return std::nullopt;
  return std::string(*reason);
}

std::optional<os::DriveReview> Service::owner_review(const api::ReadyScan& scan,
                                                     tree::NodeRef node) const {
  const tree::Tree& tree = *scan.tree;
  if (!review_enabled() || (deletion_ && deletion_->remote_confirmation) || !tree.is_dir(node) ||
      tree.parent(node) != tree::kRoot || scan.is_not_entered(node)) {
    return std::nullopt;
  }
  const auto review = removal::drive_review_at(tree.path(node), places_);
  if (!review || tree.folder_identity(node) != review->identity) return std::nullopt;
  return review;
}

bool Service::can_review_owner(const api::ReadyScan& scan, tree::NodeRef node) const {
  const auto review = owner_review(scan, node);
  return review &&
         removal::open_reviewed_target(tree_item(root_path_, *scan.tree, node), places_, *review)
             .has_value();
}

std::expected<void, api::DeleteRefusal> Service::start_delete(std::uint64_t scan_id,
                                                              tree::NodeRef node,
                                                              std::uint64_t attempt) {
  return start_job(scan_id, attempt, node, job_, job_attempt_, &Service::run_delete);
}

template <class Job, class Target>
std::expected<void, api::DeleteRefusal> Service::start_job(
    std::uint64_t scan_id, std::uint64_t attempt, Target target, std::shared_ptr<Job>& current,
    std::uint64_t& current_attempt,
    void (Service::*run)(const std::shared_ptr<Job>&, std::stop_token)) {
  using api::DeleteError;
  if (!deletion_) {
    return refuse(DeleteError::off, "delete is off; start maior with --allow-delete");
  }
  SetStore::Access access = set_.lock();
  std::shared_ptr<const api::ReadyScan> scan;
  {
    const std::lock_guard lock(mutex_);
    if (deleting_) return refuse(DeleteError::delete_running, "another delete runs");
    if (scanning_) return refuse(DeleteError::scan_running, "a scan runs; wait for it to finish");
    if (!ready_) return refuse(DeleteError::not_ready, "the first scan is not done yet");
    if (ready_->id != scan_id) {
      return refuse(DeleteError::stale_scan, "the last scan is gone; reload", ready_->id);
    }
    // A stale request waiting behind a mark must never make a concurrent rescan see a delete.
    if constexpr (std::is_same_v<Job, DeleteJob>) {
      if (!ready_->tree->contains(target)) return refuse(DeleteError::not_found, "no such item");
    } else {
      if (auto error = access.check(target)) return std::unexpected(*error);
    }
    scan = ready_;
    // From here no scan and no other delete can start.
    deleting_ = true;
  }
  // Until the worker exists every early exit, including an exception, releases the slot.
  struct Preparing {
    Service& owner;
    bool started = false;
    ~Preparing() {
      if (started) return;
      const std::lock_guard lock(owner.mutex_);
      owner.deleting_ = false;
      owner.idle_.notify_all();
    }
  } preparing{*this};
  auto job = [&] {
    if constexpr (std::is_same_v<Job, DeleteJob>) {
      return prepare_delete(std::move(scan), target);
    } else {
      return prepare_set_delete(std::move(scan), access.set().members());
    }
  }();
  if (!job) return std::unexpected(job.error());
  auto reservation = access.reserve_delete();
  if (!reservation) return std::unexpected(reservation.error());

  const std::lock_guard lock(mutex_);
  // The last delete thread needs the lock no more.
  if (delete_thread_.joinable()) delete_thread_.join();
  delete_thread_ = start_worker(launch_, [this, run, job = *job](std::stop_token stop) {
    // An exception here would end the process, maybe after the files are gone.
    try {
      (this->*run)(job, std::move(stop));
    } catch (const std::exception& error) {
      end_failed(*job, error.what());
    } catch (...) {
      end_failed(*job, "an unknown error");
    }
    job->release();
  });
  // Both locks are still held. Neither a poll nor the new worker can see a partial handover.
  access.hold_delete(std::move(*reservation));
  current = std::move(*job);
  current_attempt = attempt;
  preparing.started = true;
  return {};
}

template <class Job>
void Service::log_removal(Job& job, std::string_view ended_early) {
  if (!deletion_->log_file) return;
  try {
    const std::vector<DeleteLogLine> lines = job.take_log_lines(ended_early);
    if (auto failed = append_delete_log(*deletion_->log_file, lines)) {
      job.set_log_error(std::move(*failed));
    }
  } catch (...) {
    // No memory for the line: the delete itself is not changed by that.
  }
}

template <class Job>
void Service::end_failed(Job& job, std::optional<std::string_view> exception) {
  const bool started = job.removal_started();
  std::optional<std::string> problem;
  if (exception) {
    if (started) log_removal(job, std::format("the server failed: {}", *exception));
    problem = started ? std::format("the server failed after the removal started: {}", *exception)
                      : std::format("the server failed before the removal: {}; nothing was removed",
                                    *exception);
  }
  end_delete(started, [&](bool launched) { job.finish_failed(launched, std::move(problem)); });
}

api::DeleteProgress Service::delete_progress() const {
  std::shared_ptr<DeleteJob> job;
  std::uint64_t attempt;
  bool busy;
  {
    const std::lock_guard lock(mutex_);
    job = job_;
    attempt = job_attempt_;
    busy = deleting_;
  }
  auto progress = job ? job->progress() : api::DeleteProgress{};
  progress.attempt = attempt;
  progress.busy = busy;
  return progress;
}

std::expected<std::shared_ptr<DeleteJob>, api::DeleteRefusal> Service::prepare_delete(
    std::shared_ptr<const api::ReadyScan> scan, tree::NodeRef node) const {
  using api::DeleteError;
  const tree::Tree& tree = *scan->tree;
  const std::string path = tree.path(node);
  if (const auto* mount = scan->overlaps_added_mount(path))
    return refuse(DeleteError::protected_item, mount_refusal(*mount, path));
  if (const auto reason = protection(path)) {
    return refuse(DeleteError::protected_item, std::format("{} cannot be deleted", *reason));
  }
  auto item = tree_item(root_path_, tree, node);
  auto target = removal::open_target(item, removal::protected_identities(places_));
  if (!target) return disk_refusal(std::move(target.error()));
  return std::make_shared<DeleteJob>(std::move(scan), node, std::move(*target), std::move(item));
}

void Service::run_delete(const std::shared_ptr<DeleteJob>& job, std::stop_token stop) {
  const JobEnd end = job->run(*deletion_->confirmation, stop);
  log_removal(*job, end == JobEnd::stopped ? "stopped" : "");
  if (end != JobEnd::removed) {
    if (end == JobEnd::failed) job->finish_failed(false);
    end_delete(false);
    return;
  }
  if (job->errors() > 0) {
    end_failed(*job);
    return;
  }
  const api::ReadyScan& old = job->scan();
  tree::Pruned pruned = tree::without_subtree(*old.tree, job->node(), deletion_->memory);
  const bool rescan = old.stats.shared_clones || pruned.split_hard_links;
  const tree::NodeRef parent = pruned.parent;
  const std::string path = old.tree->path(job->node());
  const std::uint64_t id = install(old, std::move(pruned));
  set_.forget({path});
  job->finish_done(id, parent);
  // Refresh shared clones and any link names that changed on disk during the delete.
  end_delete(rescan);
}

// The tree after a delete without errors becomes the ready one, with a new scan id. The old one
// is freed here unless a request still holds it.
std::uint64_t Service::install(const api::ReadyScan& old, tree::Pruned pruned) {
  auto tree = std::make_shared<const tree::Tree>(std::move(pruned.tree));
  api::ScanStats stats = old.stats;
  stats.files = tree->files(tree::kRoot);
  stats.dirs = tree->dirs(tree::kRoot);
  stats.allocated = tree->allocated(tree::kRoot);
  stats.logical = tree->logical(tree::kRoot);
  auto groups = old.file_groups->pick({pruned.old_of_new.data(), pruned.old_of_new.size()});
  std::vector<std::string> not_entered;
  for (const tree::NodeRef node : old.not_entered) not_entered.push_back(old.tree->path(node));
  std::vector<api::CrossedMount> crossed;
  for (const auto& mount : old.crossed_mounts) {
    if (const auto node = query::resolve(*tree, mount.path))
      crossed.push_back({mount.path, tree->allocated(*node), mount.added});
  }
  std::shared_ptr<const api::ReadyScan> replaced;
  std::shared_ptr<const api::ReadyScan> scan;
  std::uint64_t id = 0;
  {
    const std::lock_guard lock(mutex_);
    id = next_id_++;
    scan = std::make_shared<const api::ReadyScan>(
        api::ReadyScan{.id = id,
                       .tree = tree,
                       .stats = stats,
                       .file_groups = std::move(groups),
                       .not_entered = nodes_of(*tree, not_entered),
                       .read_errors = old.read_errors,
                       .crossed_mounts = std::move(crossed),
                       .skipped_mounts = old.skipped_mounts});
    replaced = std::exchange(ready_, scan);
  }
  replaced.reset();
  if (rules_) rules_->set_tree(std::move(scan));
  return id;
}

void Service::end_delete(bool rescan, FunctionRef<void(bool)> finish) {
  set_.release_delete();
  {
    const std::lock_guard publication(publication_);
    const std::lock_guard lock(mutex_);
    if (rescan) {
      try {
        start_scan_locked();
      } catch (const std::exception& error) {
        error_ = std::format("the scan after a delete could not start: {}", error.what());
      }
    }
    // A client may stop polling on the first terminal reply. Report only an actual launch.
    finish(scanning_);
    deleting_ = false;
  }
  idle_.notify_all();
}

void Service::run_scan(std::uint64_t id, std::shared_ptr<ScanProgress> progress,
                       std::chrono::steady_clock::time_point started, std::stop_token stop) {
  try {
    scan_steps(id, std::move(progress), started, std::move(stop));
  } catch (const std::exception& error) {
    end_scan_failed(error.what());
  } catch (...) {
    end_scan_failed("an unknown error");
  }
}

void Service::name_shape(const std::shared_ptr<const store::Shape>& shape, std::stop_token stop) {
  os::run_thread_at_full_speed();
  const auto start = std::chrono::steady_clock::now();
  auto pass = guided_names(root_path_, *shape, {}, std::move(stop));
  const auto named = std::ranges::count_if(pass.names, [](const auto& n) { return !n.empty(); });
  cache_.log(std::format("last scan: named {} of {} blocks in {} ms ({} folders, {} entries)",
                         named, shape->blocks.size(), millis_since(start), pass.folders,
                         pass.entries));
  auto names = std::make_shared<const std::vector<std::string>>(std::move(pass.names));
  const std::lock_guard lock(mutex_);
  if (shape_ == shape) shape_names_ = std::move(names);
}

std::shared_ptr<LiveMap> Service::start_live_map(ScanProgress& progress) {
  std::shared_ptr<const store::Shape> shape;
  bool rescan = false;
  bool multiple_volumes = !progress.added_mounts.empty();
  {
    const std::lock_guard lock(mutex_);
    rescan = ready_ != nullptr;
    if (ready_ && !ready_->crossed_mounts.empty()) multiple_volumes = true;
    if (!rescan) shape = shape_;
  }
  if (rescan) {
    // The save of the scan before also makes its shape: about 50 ms. Past the bound the rescan
    // starts without it, as a first run.
    std::unique_lock lock(save_mutex_);
    if (saved_.wait_for(lock, kShapeWait, [this] { return !saving_; })) shape = rescan_shape_;
  }
  if (shape && shape->blocks.empty()) shape.reset();
  const bool guess = !shape;
  auto tracker = std::make_shared<LiveTracker>(std::move(shape));
  progress.tracker = tracker.get();
  auto live = std::make_shared<LiveMap>(std::move(tracker),
                                        multiple_volumes ? std::nullopt : known_total());
  if (guess) live->start_quick_pass(root_path_);
  return live;
}

// A volume root: its used bytes are known before the walk ends.
std::optional<std::uint64_t> Service::known_total() const {
  if (!estimates_.nodes || !volume_) return std::nullopt;
  const auto nodes = estimates_.nodes(root_path_);
  if (!nodes || nodes->mount_point != root_path_) return std::nullopt;
  const auto volume = volume_(root_path_);
  if (!volume || volume->free > volume->total) return std::nullopt;
  return volume->total - volume->free;
}

void Service::end_scan_failed(std::string_view what) {
  {
    const std::lock_guard lock(mutex_);
    scanning_ = false;
    mount_.reset();
    live_.reset();
    cancelled_ = false;
    error_ = std::format("the scan of {} failed: {}", root_path_, what);
  }
  idle_.notify_all();
}

void Service::scan_steps(std::uint64_t id, std::shared_ptr<ScanProgress> progress,
                         std::chrono::steady_clock::time_point started, std::stop_token stop) {
  std::shared_ptr<const api::ReadyScan> base;
  tree::NodeRef target;
  {
    const std::lock_guard lock(mutex_);
    if (mount_) {
      base = ready_;
      target = mount_->node;
    }
  }
  std::shared_ptr<LiveMap> live;
  if (!base) {
    const auto expected = estimate();
    std::shared_ptr<const store::Shape> shape;
    {
      const std::lock_guard lock(mutex_);
      expected_ = expected;
      if (!ready_ && !shape_names_) shape = shape_;
    }
    // Only this thread starts the guided pass, once, alongside the scan.
    if (shape && !guided_.joinable()) {
      guided_ =
          std::jthread([this, shape, stop = guided_stop_.get_token()] { name_shape(shape, stop); });
    }
    live = start_live_map(*progress);
    const std::lock_guard lock(mutex_);
    live_ = live;
  }
  auto outcome = base ? scan_mount(scan_, *base, target, *progress, stop)
                      : scan_or_error(scan_, root_path_, *progress, stop);
  // A scan that ended whole before the stop counts.
  const bool cancelled = !outcome && stop.stop_requested();
  std::shared_ptr<const api::ReadyScan> scan;
  std::optional<SavedScan> finished;
  if (outcome) {
    if (outcome->added_mount) {
      const auto& point = *outcome->added_mount;
      std::erase_if(progress->added_mounts,
                    [&](const CrossPoint& old) { return old.path == point.path; });
      progress->added_mounts.push_back(std::move(*outcome->added_mount));
    }
    auto tree = std::make_shared<const tree::Tree>(std::move(outcome->tree));
    const api::ScanStats stats{
        .files = tree->files(tree::kRoot),
        .dirs = tree->dirs(tree::kRoot),
        .allocated = tree->allocated(tree::kRoot),
        .logical = tree->logical(tree::kRoot),
        .errors = outcome->errors,
        .elapsed_ms = millis_since(started),
        .finished_unix_ms = unix_millis_now(),
        .mft = outcome->mft,
        .fallback = std::move(outcome->fallback),
        .denied = outcome->denied,
        .shared_clones = outcome->shared_clones,
    };
    scan = std::make_shared<const api::ReadyScan>(
        api::ReadyScan{.id = id,
                       .tree = std::move(tree),
                       .stats = stats,
                       .not_entered = std::move(outcome->not_entered),
                       .read_errors = std::move(outcome->read_errors),
                       .crossed_mounts = std::move(outcome->crossed_mounts),
                       .skipped_mounts = std::move(outcome->skipped_mounts)});
    // The persistent preview and the estimate belong to the original scope.
    if (progress->added_mounts.empty())
      finished = SavedScan{.root = root_path_,
                           .files = stats.files,
                           .dirs = stats.dirs,
                           .allocated = stats.allocated,
                           .finished_unix_ms = stats.finished_unix_ms};
  }
  std::shared_ptr<const api::ReadyScan> old;
  {
    const std::lock_guard lock(mutex_);
    cancelled_ = cancelled || (base && stop.stop_requested());
    scan_committed_ = true;
    live_.reset();
    if (cancelled_) {
      old = std::move(scan);
      error_.reset();
    } else if (scan) {
      // Full scans publish before writing estimates. A mount's progress names a node in
      // the previous tree, so keep that tree current until the progress is cleared.
      if (!base) old = std::exchange(ready_, scan);
      error_.reset();
      shape_.reset();
      shape_names_.reset();
    } else {
      error_ = outcome.error();
    }
  }
  // Release the previous full scan outside the service lock.
  old.reset();
  if (!base && scan && rules_) rules_->set_tree(scan);
  if (finished && estimates_.saved_scans) (void)save_scan(*estimates_.saved_scans, *finished);
  if (scan) {
    // A previous save can outlast the bounded wait in start_live_map. Let it finish before
    // transferring ownership of saving_ so it cannot clear the new worker's flag.
    if (saver_.joinable()) saver_.join();
    const std::lock_guard lock(save_mutex_);
    try {
      saver_ = start_worker(launch_, [this, id, scan, persist = finished.has_value()](
                                         std::stop_token) { save_shape(id, scan, persist); });
      saving_ = true;
    } catch (...) {
      // The preview is optional. Its failure must not invalidate an already published scan.
      rescan_shape_.reset();
    }
  }
  if (base && scan && rules_) rules_->set_tree(scan);
  {
    const std::lock_guard lock(mutex_);
    if (base && scan) {
      added_mounts_ = std::move(progress->added_mounts);
      ready_ = std::move(scan);  // base keeps the old tree alive until after unlocking
    }
    mount_.reset();
    scanning_ = false;
  }
  idle_.notify_all();
}

void Service::save_shape(std::uint64_t id, const std::shared_ptr<const api::ReadyScan>& scan,
                         bool persist) {
  if (persist) cache_.save(id, *scan->tree, scan->stats.finished_unix_ms);
  // Only in memory, with every block hashed: the live map of the next rescan matches by it. No
  // memory for it: the rescan has no shape.
  std::shared_ptr<const store::Shape> shape;
  try {
    shape = std::make_shared<const store::Shape>(
        store::make_shape(*scan->tree, 0, store::new_salt(), scan->stats.finished_unix_ms, {}));
  } catch (...) {
    shape.reset();
  }
  {
    const std::lock_guard lock(save_mutex_);
    rescan_shape_ = std::move(shape);
    saving_ = false;
  }
  saved_.notify_all();
}

}  // namespace maior::server

namespace maior::server {

using api::DeleteError;

std::optional<api::DeleteRefusal> Service::mark_refusal_locked() const {
  if (!review_enabled()) {
    return api::DeleteRefusal{.error = DeleteError::off,
                              .message = "delete is off; start maior with --allow-delete"};
  }
  if (deleting_)
    return api::DeleteRefusal{.error = DeleteError::delete_running,
                              .message = "a delete runs; wait for it to end"};
  // The page shows the map before only as a picture while the rescan runs.
  if (rescan_locked())
    return api::DeleteRefusal{.error = DeleteError::scan_running,
                              .message = "a scan runs; wait for it to end"};
  return std::nullopt;
}

std::expected<Service::MarkEdit, api::DeleteRefusal> Service::begin_marks(
    std::uint64_t revision, std::optional<MarkTarget> target) {
  MarkEdit edit(set_);
  {
    const std::lock_guard lock(mutex_);
    if (auto error = mark_refusal_locked()) return std::unexpected(*error);
    if (target) {
      if (!ready_) return refuse(DeleteError::not_ready, "the first scan is not done yet");
      if (ready_->id != target->scan_id)
        return refuse(DeleteError::stale_scan, "the last scan is gone; reload", ready_->id);
      if (!ready_->tree->contains(target->node))
        return refuse(DeleteError::not_found, "no such item");
    }
    edit.scan_ = ready_;
  }
  if (auto error = edit.access_.check(revision)) return std::unexpected(*error);
  return edit;
}

SetStore::Written Service::commit_marks(MarkEdit& edit, MarkWrite write) {
  // Path and ownership checks may have outlasted the scan that supplied the node. Once the
  // version is pinned here, the next scan can start only after the store finishes writing.
  const std::lock_guard publication(publication_);
  {
    const std::lock_guard lock(mutex_);
    if (auto error = mark_refusal_locked()) return std::unexpected(*error);
    if (ready_ != edit.scan_)
      return refuse(DeleteError::stale_scan, "the last scan is gone; reload",
                    ready_ ? ready_->id : 0);
  }
  if (write == MarkWrite::unchanged) return edit.access_.revision();
  if (write == MarkWrite::undo) return edit.access_.undo();
  return edit.access_.commit(write == MarkWrite::change);
}

// The single delete would take it: not protected, and found on disk as the tree has it.
std::optional<api::DeleteRefusal> Service::addable(
    const tree::Tree& tree, tree::NodeRef node,
    std::span<const os::FileIdentity> protected_ids) const {
  if (const auto reason = protection(tree.path(node))) {
    return api::DeleteRefusal{.error = DeleteError::protected_item,
                              .message = std::format("{} cannot be deleted", *reason)};
  }
  auto target = removal::open_target(tree_item(root_path_, tree, node), protected_ids);
  if (!target) return disk_refusal(std::move(target.error())).error();
  return std::nullopt;
}

bool Service::overlaps_paused(const api::ReadyScan& scan, const removal::DeleteSet& set,
                              std::string_view path, std::optional<tree::NodeRef> self) {
  const tree::Tree& tree = *scan.tree;
  return std::ranges::any_of(set.members(), [&](const removal::SetMember& member) {
    if (member.path == path) return self && !member.matches_kind(tree.is_dir(*self));
    if (!removal::is_inside(path, member.path) && !removal::is_inside(member.path, path))
      return false;
    const auto node = query::resolve(tree, member.path);
    return node && (!member.matches_kind(tree.is_dir(*node)) || scan.pauses_mark(member));
  });
}

std::expected<api::SetView, api::DeleteRefusal> Service::delete_set(bool check) const {
  if (!review_enabled()) {
    return refuse(DeleteError::off, "delete is off; start maior with --allow-delete");
  }
  auto copy = set_.copy();
  if (!copy) return std::unexpected(copy.error());
  api::SetView view{.revision = copy->revision, .warnings = std::move(copy->warnings)};
  const auto scan = ready();
  const tree::Tree* tree = scan ? scan->tree.get() : nullptr;
  if (scan) view.scan_id = scan->id;
  // Resolve together before moving any paths out of the copy. Consume each
  // member followed by its exclusions in the same order below.
  std::vector<tree::NodeRef> nodes;
  if (tree) {
    std::vector<std::string_view> paths;
    for (const auto& member : copy->members) {
      paths.push_back(member.path);
      for (const auto& kept : member.kept) paths.push_back(kept.path);
    }
    nodes = query::resolve_many(*tree, paths);
  }
  std::size_t next = 0;
  const auto next_node = [&] { return tree ? nodes.at(next++) : tree::kNoNode; };
  std::vector<os::FileIdentity> protected_ids;
  if (check && tree) protected_ids = removal::protected_identities(places_);
  for (removal::SetMember& member : copy->members) {
    api::SetMember shown{.entry = member.entry, .path = member.path, .node = next_node()};
    shown.owner_reviewed = member.drive_review.has_value();
    if (member.drive_review && shown.node != tree::kNoNode &&
        (tree->path(shown.node) != member.path ||
         tree->folder_identity(shown.node) != member.drive_review->identity)) {
      shown.node = tree::kNoNode;
      shown.changed = "the reviewed drive folder changed";
    } else if (shown.node != tree::kNoNode && !member.matches_kind(tree->is_dir(shown.node))) {
      shown.paused_node = std::exchange(shown.node, tree::kNoNode);
      if (!member.kept.empty())
        shown.changed =
            "A file replaced the marked folder. Unmark the old folder and its exclusions before "
            "marking the file.";
      else if (member.kind == removal::MarkKind::unknown)
        shown.changed =
            "This older mark has no recorded file or folder type. Check the item on Disk and mark "
            "it again.";
      else if (tree->is_dir(shown.paused_node))
        shown.changed =
            "A folder replaced the marked file. Check its contents on Disk and mark the folder "
            "again.";
      else
        shown.changed =
            "A file replaced the marked folder. Check the file on Disk and mark it again.";
    }
    if (shown.node != tree::kNoNode) {
      if (const auto* mount = scan->pauses_mark(member)) {
        shown.paused_node = std::exchange(shown.node, tree::kNoNode);
        shown.changed = mount->contains(member.path)
                            ? "This item is on a mounted volume. Unmark it in To delete."
                            : "This folder contains a mounted folder. Unmark it and choose items "
                              "on this disk instead.";
      }
    }
    std::vector<tree::NodeRef> counted;
    counted.reserve(member.kept.size());
    for (removal::KeptPlace& kept : member.kept) {
      api::SetKept item{.entry = kept.entry, .path = std::move(kept.path)};
      item.node = next_node();
      if (shown.node != tree::kNoNode) {
        counted.push_back(item.node);
        item.unsure = unsure_kept(*tree, shown.node, shown.path, item.path);
      }
      if (item.node != tree::kNoNode) {
        item.allocated = tree->allocated(item.node);
        item.files = tree->files(item.node);
      }
      shown.kept.push_back(std::move(item));
    }
    if (shown.node != tree::kNoNode) {
      tree::normalize_kept(*tree, shown.node, counted);
      for (const tree::NodeRef node : counted) shown.kept_allocated += tree->allocated(node);
      const tree::CutSize going = tree::removed_by(*tree, {.node = shown.node, .kept = counted});
      if (going.hard_links) view.hard_links = true;
      shown.dir = tree->is_dir(shown.node);
      shown.allocated = going.allocated;
      shown.files = going.files;
      if (check) {
        const auto item = tree_item(root_path_, *tree, shown.node);
        auto target = member.drive_review
                          ? removal::open_reviewed_target(item, places_, *member.drive_review)
                          : removal::open_target(item, protected_ids);
        if (!target) {
          shown.changed = std::move(target.error().message);
        } else {
          check_kept_items(*tree, shown, counted, *target);
        }
        for (const api::SetKept& kept : shown.kept) {
          if (kept.unsure && !shown.changed) shown.changed = kept.unsure;
        }
      }
      ++view.present;
      view.allocated += shown.allocated;
      view.files += shown.files;
    }
    view.kept += shown.kept.size();
    view.members.push_back(std::move(shown));
  }
  std::ranges::stable_sort(view.members, [](const api::SetMember& a, const api::SetMember& b) {
    const bool a_here = a.node != tree::kNoNode;
    const bool b_here = b.node != tree::kNoNode;
    if (a_here != b_here) return a_here;
    if (a.allocated != b.allocated) return a.allocated > b.allocated;
    return a.path < b.path;
  });
  return view;
}

std::expected<api::SetEditDone, api::DeleteRefusal> Service::add_to_set(std::uint64_t scan_id,
                                                                        tree::NodeRef node,
                                                                        std::uint64_t expected) {
  return mark(scan_id, node, expected, MarkIntent::ordinary);
}

std::expected<api::SetEditDone, api::DeleteRefusal> Service::mark_drive_folder(
    std::uint64_t scan_id, tree::NodeRef node, std::uint64_t expected) {
  return mark(scan_id, node, expected, MarkIntent::reviewed_owner);
}

std::expected<api::SetEditDone, api::DeleteRefusal> Service::mark(std::uint64_t scan_id,
                                                                  tree::NodeRef node,
                                                                  std::uint64_t expected,
                                                                  MarkIntent intent) {
  auto draft = begin_marks(expected, MarkTarget{scan_id, node});
  if (!draft) return std::unexpected(draft.error());
  const tree::Tree& tree = *draft->scan()->tree;
  std::string path = tree.path(node);
  removal::DeleteSet& set = draft->set();
  const auto existing = std::ranges::find(set.members(), path, &removal::SetMember::path);
  const bool member = existing != set.members().end();
  const bool resume = member && !existing->matches_kind(tree.is_dir(node));
  if (const auto* mount = draft->scan()->overlaps_added_mount(path))
    return refuse(DeleteError::protected_item, mount_refusal(*mount, path));
  if (overlaps_paused(*draft->scan(), set, path, std::nullopt))
    return refuse(DeleteError::changed, "review the paused mark in To delete first");
  std::optional<os::DriveReview> reviewed;
  if (intent == MarkIntent::reviewed_owner) {
    if (member || set.holder(path)) return refuse(DeleteError::changed, "already marked");
    reviewed = owner_review(*draft->scan(), node);
    if (!reviewed) {
      return refuse(DeleteError::protected_item,
                    "this folder is not eligible for an ownership exception");
    }
    const auto target =
        removal::open_reviewed_target(tree_item(root_path_, tree, node), places_, *reviewed);
    if (!target) return disk_refusal(target.error());
  } else if (resume || (!member && set.holder(path) == nullptr)) {
    if (resume && (existing->drive_review || !existing->kept.empty()))
      return refuse(DeleteError::changed, "unmark the old folder in To delete first");
    if (auto refusal = addable(tree, node, removal::protected_identities(places_))) {
      return std::unexpected(std::move(*refusal));
    }
    // Replace only the draft, in one undoable change. No exclusion or owner review can be lost.
    if (resume) set.remove(existing->entry);
  }
  const removal::SetEdit edit =
      set.add(std::move(path), std::move(reviewed), removal::mark_kind(tree.is_dir(node)));
  if (edit.change == removal::SetChange::full) {
    return refuse(DeleteError::set_full,
                  "too many items are marked to delete; delete them or unmark some first");
  }
  const auto revision = commit_marks(
      *draft, edit.change == removal::SetChange::added ? MarkWrite::change : MarkWrite::unchanged);
  if (!revision) return std::unexpected(revision.error());
  return api::SetEditDone{.result = result_of(edit.change, api::SetResult::added),
                          .absorbed = edit.absorbed,
                          .revision = *revision};
}

std::expected<api::SetEditDone, api::DeleteRefusal> Service::keep_in_set(std::uint64_t scan_id,
                                                                         tree::NodeRef node,
                                                                         std::uint64_t expected) {
  auto draft = begin_marks(expected, MarkTarget{scan_id, node});
  if (!draft) return std::unexpected(draft.error());
  const auto& tree = *draft->scan()->tree;
  const auto path = tree.path(node);
  if (const auto* mount = draft->scan()->overlaps_added_mount(path))
    return refuse(DeleteError::protected_item, mount_refusal(*mount, path));
  if (overlaps_paused(*draft->scan(), draft->set(), path, node))
    return refuse(DeleteError::changed, "review the paused mark in To delete first");
  const auto edit = draft->set().keep(path);
  if (!edit) return refuse(DeleteError::not_in_set, "the item is not inside a marked item");
  if (edit->change == removal::SetChange::full) {
    return refuse(DeleteError::set_full,
                  "too many items are marked to delete; delete them or unmark some first");
  }
  const auto revision = commit_marks(
      *draft, edit->change == removal::SetChange::added ? MarkWrite::change : MarkWrite::unchanged);
  if (!revision) return std::unexpected(revision.error());
  return api::SetEditDone{.result = result_of(edit->change, api::SetResult::kept),
                          .absorbed = edit->absorbed,
                          .revision = *revision};
}

std::expected<api::SetRemoveDone, api::DeleteRefusal> Service::remove_from_set(
    const removal::SetSelection& selection, std::uint64_t expected) {
  auto draft = begin_marks(expected);
  if (!draft) return std::unexpected(draft.error());
  const auto removed = draft->set().remove_selected(selection);
  if (!removed) return refuse(DeleteError::stale_revision, "the marked items changed; reload them");
  if (*removed == 0) return refuse(DeleteError::not_found, "no such marked item");
  const auto revision = commit_marks(*draft);
  if (!revision) return std::unexpected(revision.error());
  return api::SetRemoveDone{.removed = *removed, .revision = *revision};
}

std::expected<std::uint64_t, api::DeleteRefusal> Service::unkeep_in_set(std::uint64_t entry,
                                                                        std::uint64_t expected) {
  auto draft = begin_marks(expected);
  if (!draft) return std::unexpected(draft.error());
  if (const auto scan = draft->scan()) {
    for (const auto& member : draft->set().members()) {
      const auto kept = std::ranges::find(member.kept, entry, &removal::KeptPlace::entry);
      if (kept == member.kept.end()) continue;
      if (scan->pauses_mark(member) || scan->overlaps_added_mount(kept->path))
        return refuse(DeleteError::changed, "unmark the folder in To delete first");
      const auto node = query::resolve(*scan->tree, member.path);
      if (node && !member.matches_kind(scan->tree->is_dir(*node)))
        return refuse(DeleteError::changed, "unmark the old folder in To delete first");
      break;
    }
  }
  if (!draft->set().unkeep(entry)) {
    return refuse(DeleteError::not_found, "no such excluded item");
  }
  return commit_marks(*draft);
}

std::expected<std::uint64_t, api::DeleteRefusal> Service::clear_set(std::uint64_t expected) {
  auto draft = begin_marks(expected);
  if (!draft) return std::unexpected(draft.error());
  const bool remember = !draft->set().empty();
  draft->set().clear();
  // Clearing an empty set changes the revision, as before, but leaves no undo step.
  return commit_marks(*draft, remember ? MarkWrite::change : MarkWrite::clear_empty);
}

std::expected<std::uint64_t, api::DeleteRefusal> Service::undo_set(std::uint64_t revision) {
  auto draft = begin_marks(revision);
  if (!draft) return std::unexpected(draft.error());
  return commit_marks(*draft, MarkWrite::undo);
}

std::expected<void, api::DeleteRefusal> Service::start_set_delete(std::uint64_t scan_id,
                                                                  std::uint64_t revision,
                                                                  std::uint64_t attempt) {
  return start_job(scan_id, attempt, revision, set_job_, set_job_attempt_,
                   &Service::run_set_delete);
}

std::expected<std::shared_ptr<SetDeleteJob>, api::DeleteRefusal> Service::prepare_set_delete(
    std::shared_ptr<const api::ReadyScan> scan,
    const std::vector<removal::SetMember>& set_members) const {
  const tree::Tree& tree = *scan->tree;
  std::vector<SetJobMember> members;
  auto protected_ids = removal::protected_identities(places_);
  std::uint64_t kept_count = 0;
  for (const removal::SetMember& member : set_members) {
    // Only the path of a node, in the spelling of the tree, names it.
    const auto node = query::resolve(tree, member.path);
    if (!node || tree.path(*node) != member.path) continue;
    if (!member.matches_kind(tree.is_dir(*node)) || scan->pauses_mark(member))
      return refuse(DeleteError::changed, "review or unmark the paused items in To delete first");
    if (!member.drive_review && protection(member.path)) continue;
    SetJobMember job{.node = *node, .item = tree_item(root_path_, tree, *node)};
    if (member.drive_review) {
      // Never downgrade the reviewed item to a path-only mark, even when
      // a replacement at this path would otherwise be eligible.
      if (deletion_->remote_confirmation || scan->is_not_entered(*node)) {
        return refuse(DeleteError::protected_item, "drive review requires a local folder");
      }
      auto checked = removal::open_reviewed_target(job.item, places_, *member.drive_review);
      if (!checked) return disk_refusal(std::move(checked.error()));
      job.drive_review = member.drive_review;
    } else {
      // A saved mark can now be on a mount, even if its device and inode are unchanged.
      // Refuse protected targets before asking. Other changes still skip just that member.
      auto checked = removal::open_target(job.item, protected_ids);
      if (!checked && checked.error().error == removal::CheckError::protected_item)
        return disk_refusal(std::move(checked.error()));
    }
    std::vector<tree::NodeRef> kept_nodes;
    kept_nodes.reserve(member.kept.size());
    for (const removal::KeptPlace& kept : member.kept) {
      if (auto unsure = unsure_kept(tree, *node, member.path, kept.path)) {
        job.skip = std::format("{}; nothing of this item was removed", *unsure);
        break;
      }
      const auto found = query::resolve(tree, kept.path);
      if (found) kept_nodes.push_back(*found);
      // Gone from the tree: an item of that name that came back stays all the same.
      job.keep.add(found ? names_between(tree, *node, *found)
                         : names_below(member.path, kept.path));
    }
    if (job.skip) {
      members.push_back(std::move(job));
      continue;
    }
    tree::normalize_kept(tree, *node, kept_nodes);
    job.kept = std::move(kept_nodes);
    const tree::CutSize going = tree::removed_by(tree, {.node = *node, .kept = job.kept});
    job.bytes = going.allocated;
    job.files = going.files;
    for (const tree::NodeRef kept : job.kept) {
      job.kept_items.push_back(tree_item({}, tree, kept, *node));
    }
    kept_count += job.kept.size();
    members.push_back(std::move(job));
  }
  if (members.empty()) {
    return refuse(DeleteError::set_empty, "no marked item is in the last scan");
  }
  if (std::ranges::all_of(members, [](const SetJobMember& m) { return m.skip.has_value(); })) {
    return refuse(DeleteError::set_empty,
                  std::format("no marked item can be deleted: {}", *members.front().skip));
  }
  return std::make_shared<SetDeleteJob>(std::move(scan), std::move(members),
                                        std::move(protected_ids), kept_count, deletion_->home);
}

void Service::run_set_delete(const std::shared_ptr<SetDeleteJob>& job, std::stop_token stop) {
  const JobEnd end = job->run(*deletion_->confirmation, stop);
  log_removal(*job, end == JobEnd::stopped ? "stopped" : "");
  if (end == JobEnd::cancelled) {
    end_delete(false);
    return;
  }
  set_.forget(job->removed_paths());
  set_.lock().drop_undo();
  if (end == JobEnd::stopped) {
    job->finish_failed(false);
    end_delete(false);
    return;
  }
  if (job->errors() > 0) {
    end_failed(*job);
    return;
  }
  const api::ReadyScan& old = job->scan();
  const std::vector<tree::Cut> cuts = job->clean_cuts();
  std::uint64_t id = old.id;
  bool rescan = false;
  if (!cuts.empty()) {
    auto pruned = tree::without_parts(*old.tree, cuts, deletion_->memory);
    rescan = old.stats.shared_clones || pruned.split_hard_links;
    id = install(old, std::move(pruned));
  }
  job->finish_done(id);
  end_delete(rescan);
}

api::SetDeleteProgress Service::set_delete_progress() const {
  std::shared_ptr<SetDeleteJob> job;
  std::uint64_t attempt;
  bool busy;
  {
    const std::lock_guard lock(mutex_);
    job = set_job_;
    attempt = set_job_attempt_;
    busy = deleting_;
  }
  auto progress = job ? job->progress() : api::SetDeleteProgress{};
  progress.attempt = attempt;
  progress.busy = busy;
  return progress;
}

std::shared_ptr<const api::RulesState> Service::rules_state() const {
  return rules_ ? rules_->state() : nullptr;
}

void Service::wait_rules_idle() const {
  if (rules_) rules_->wait_idle();
}

std::uint64_t Service::reload_rules() { return rules_ ? rules_->reload() : 0; }

std::expected<std::uint64_t, api::RulesRefusal> Service::set_rule_off(std::string_view rule,
                                                                      bool off) {
  if (!rules_) {
    return std::unexpected(api::RulesRefusal{.error = api::RulesError::not_found,
                                             .message = "this server has no rules"});
  }
  return rules_->set_off(rule, off);
}

}  // namespace maior::server
