#include "scan/walk.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "scan/cross.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "scan/thread_pool.h"
#include "scan/track.h"
#include "util/saturate.h"

#if defined(_WIN32)
#include "scan/windows_links.h"
#include "scan/windows_mft.h"
#endif

namespace maior {

std::size_t LinkSet::KeyHash::operator()(const Key& key) const noexcept {
  const auto dev = static_cast<std::uint32_t>(key.dev);
  return std::hash<std::uint64_t>{}(key.file_id ^ (std::uint64_t{dev} << 32));
}

void LinkSet::add(std::int32_t dev, std::uint64_t file_id, Link link) {
  const Key key{dev, file_id};
  Shard& shard = shards_[KeyHash{}(key) % shards_.size()];
  std::lock_guard lock(shard.mutex);
  shard.files[key].push_back(std::move(link));
}

std::vector<std::vector<Link>> LinkSet::take() {
  std::vector<std::vector<Link>> groups;
  for (Shard& shard : shards_) {
    std::lock_guard lock(shard.mutex);
    for (auto& [key, links] : shard.files) groups.push_back(std::move(links));
    shard.files.clear();
  }
  return groups;
}

namespace {

// Fixed-size chunks: no realloc copies and no half-empty capacity on big trees. File records and
// names never move once written, so the record log can point at them during the walk.
constexpr std::size_t kNodeChunk = 16 * 1024;
constexpr std::size_t kFileChunk = 32 * 1024;
constexpr std::size_t kNameChunk = 2 * 1024 * 1024;

struct NodeRecord {
  std::uint32_t id = 0;
  std::uint32_t parent = kNoParent;
  Totals own;
  Name name;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  os::FileIdentity identity;
};
static_assert(sizeof(NodeRecord) == 80);

// A dir id, not a path: paths are rebuilt after the walk, so tasks don't carry them.
struct RawSkip {
  std::uint32_t dir = 0;
  std::string name;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  os::FileIdentity identity;
  std::uint64_t mount_id = 0;
};

struct RawError {
  ErrorKind kind = ErrorKind::read_dir;
  std::uint32_t dir = 0;
  std::string entry;
  std::error_code error;
};

struct DirTask {
  Name name;
  std::uint32_t id = 0;
  std::uint32_t parent = kNoParent;
  // The nearest tracked folder at or above this one; `tracked`: this folder is that one.
  std::uint32_t track = 0;
  bool tracked = false;
  bool pinned = false;
  bool probe = false;            // the tracker may split it once its listing is read
  std::uint32_t key = kNoTrack;  // the tracker asks about the entries of this folder
  std::uint64_t self_allocated = 0;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  os::FileIdentity identity;
  std::uint64_t mount_id = 0;
  std::shared_ptr<const os::Dir> parent_dir;
};

// A folder of a split or probed folder, held until the listing is read.
struct HeldDir {
  DirTask task;
  std::uint64_t claim = 0;
};

// The folders with a claim from all split folders, the largest on top; equal claims in the order
// they came. Only split folders add here: a few hundred folders in a scan.
class ClaimedDirs {
 public:
  // Moves in the held folders that have a claim; returns how many.
  std::size_t add(std::vector<HeldDir>& held) {
    std::size_t added = 0;
    const std::lock_guard lock(mutex_);
    for (HeldDir& child : held) {
      if (child.claim == 0) continue;
      heap_.push_back({.claim = child.claim, .order = next_++, .task = std::move(child.task)});
      std::ranges::push_heap(heap_, smaller);
      ++added;
    }
    return added;
  }

  [[nodiscard]] std::optional<DirTask> take_largest() {
    const std::lock_guard lock(mutex_);
    if (heap_.empty()) return std::nullopt;
    std::ranges::pop_heap(heap_, smaller);
    DirTask task = std::move(heap_.back().task);
    heap_.pop_back();
    return task;
  }

 private:
  struct Entry {
    std::uint64_t claim = 0;
    std::uint64_t order = 0;
    DirTask task;
  };
  static bool smaller(const Entry& a, const Entry& b) {
    return a.claim != b.claim ? a.claim < b.claim : a.order > b.order;
  }

  std::mutex mutex_;
  std::vector<Entry> heap_;
  std::uint64_t next_ = 0;
};

// Written by one worker only; padded to its own cache line against false sharing.
struct alignas(128) WorkerResults {
  WorkerResults(std::size_t buffer_size, std::pmr::memory_resource* memory)
      : memory(memory), buffer(buffer_size), chunk(memory) {}

  void add_node(NodeRecord node) {
    if (nodes.empty() || nodes.back().size() == kNodeChunk) {
      nodes.emplace_back(memory).reserve(kNodeChunk);
    }
    nodes.back().push_back(std::move(node));
  }

  std::vector<Link> clones;

  void add_file(const os::Entry& entry, std::uint64_t allocated, std::uint64_t logical,
                std::uint32_t parent) {
    const std::string_view name = entry.name;
    if (chunk.records.size() == chunk.records.capacity() ||
        chunk.names.size() + name.size() + 1 > chunk.names.capacity()) {
      new_chunk(name.size() + 1);
    }
    const auto offset = static_cast<std::uint32_t>(chunk.names.size());
#if defined(_WIN32)
    identities.add(entry.kind == os::Kind::file ? entry.file_id : 0);
#endif
    chunk.records.push_back({.allocated = allocated,
                             .logical = logical,
                             .parent = parent,
                             .name_offset = offset,
                             .created = entry.created,
                             .modified = entry.modified});
    chunk.names.append(name);
    chunk.names.push_back('\0');
    ++files_added;
  }

  void new_chunk(std::size_t name_bytes) {
    if (!chunk.records.empty()) full_chunks.push_back(std::exchange(chunk, FileChunk(memory)));
    chunk.records.reserve(kFileChunk);
#if defined(_WIN32)
    identities.new_chunk(kFileChunk);
#endif
    chunk.names.reserve(std::max(kNameChunk, name_bytes));
    if (log != nullptr) {
      log->file_chunk(index, files_added, chunk.records.data(), chunk.records.capacity(),
                      chunk.names.data());
    }
  }

  std::pmr::memory_resource* memory;
#if defined(_WIN32)
  os::win::LinkIndex identities{memory};
#endif
  os::EntryBuffer buffer;
  std::vector<std::pmr::vector<NodeRecord>> nodes;
  FileChunk chunk;
  std::vector<FileChunk> full_chunks;
  std::vector<RawError> errors;
  std::vector<RawSkip> skipped;
  std::vector<std::uint32_t> crossed;
  std::uint64_t files_added = 0;
  RecordLog* log = nullptr;  // with a tracker
  std::size_t index = 0;
};

class Walk {
 public:
  Walk(const ScanOptions& options, std::size_t threads, std::int32_t root_dev)
      : file_mode_(options.file_mode),
        root_dev_(root_dev),
        cross_(options.cross != nullptr && !options.cross->points.empty() ? options.cross
                                                                          : nullptr),
        progress_(options.progress),
        memory_(options.memory != nullptr ? options.memory : std::pmr::get_default_resource()),
        stop_(options.stop),
        tracker_(options.tracker),
        pool_(threads) {
    workers_.reserve(pool_.size());
    for (std::size_t i = 0; i < pool_.size(); ++i) {
      workers_.emplace_back(options.buffer_size, memory_);
    }
    if (tracker_ != nullptr) {
      tracker_->begin(pool_.size());
      for (std::size_t i = 0; i < workers_.size(); ++i) {
        workers_[i].log = &tracker_->records();
        workers_[i].index = i;
      }
    }
  }

  void run(os::Dir root, Name root_name, const os::DirInfo& info) {
    auto dir = std::make_shared<const os::Dir>(std::move(root));
    DirTask task{.name = std::move(root_name),
                 .tracked = tracker_ != nullptr,
                 .pinned = progress_ && progress_->opened_mount.has_value(),
                 .key = tracker_ != nullptr ? 0 : kNoTrack,
                 .self_allocated = info.allocated,
                 .created = info.created,
                 .modified = info.modified,
                 .identity = {info.dev, info.file_id},
                 .mount_id = info.mount_id};
    pool_.run(
        [this, task = std::move(task), dir = std::move(dir)](std::size_t worker) mutable {
          if (tracker_ != nullptr) tracker_->counters().submitted(worker, 0);
          read(worker, std::move(task), std::move(dir));
        },
        stop_);
  }

  [[nodiscard]] ScanResult take_result();

 private:
  void submit(std::size_t worker, DirTask task) {
    pool_.submit(worker, [this, task = std::move(task)](std::size_t w) mutable {
      open_and_read(w, std::move(task));
    });
  }

  // A task with its directory open already.
  void submit_open(std::size_t worker, DirTask task, std::shared_ptr<const os::Dir> dir) {
    pool_.submit(worker, [this, task = std::move(task), dir = std::move(dir)](
                             std::size_t w) mutable { read(w, std::move(task), std::move(dir)); });
  }

  enum class Crossing { no, same_walk, entered };

  void open_and_read(std::size_t worker, DirTask task);
  // A directory that is not on the volume of the root. Off the hot path: --cross only.
  Crossing cross(std::size_t worker, const DirTask& parent, const os::Dir& dir,
                 const os::Entry& entry, std::optional<os::DirInfo>& dir_info);
  void read(std::size_t worker, DirTask task, std::shared_ptr<const os::Dir> dir);
  static void apply(const TrackAnswer& answer, DirTask& task);
  void split_held(std::size_t worker, DirTask& task, const Totals& own, std::vector<HeldDir>& held);
  void submit_held(std::size_t worker, std::vector<HeldDir>& held);
  void finish_dir(std::size_t worker, const DirTask& task, NodeRecord node,
                  std::uint64_t first_file);
  void add_links(ScanResult& result);

  const bool file_mode_;
  const std::int32_t root_dev_;
  const CrossPlan* const cross_;
  ScanProgress* const progress_;
  std::pmr::memory_resource* const memory_;
  const std::stop_token stop_;
  Tracker* const tracker_;
  std::atomic<std::uint32_t> next_id_{1};
  LinkSet links_;
  ClaimedDirs claimed_;
  std::vector<WorkerResults> workers_;
  ThreadPool pool_;
};

void Walk::open_and_read(std::size_t worker, DirTask task) {
  auto dir = task.parent_dir->open_at(task.name.c_str());
  if (dir && task.pinned) {
    // Nothing below an added mount may be replaced by a link, another folder or a new mount.
    const auto info = dir->info();
    if (!info || info->dev != task.identity.dev || info->file_id != task.identity.file_id ||
        info->mount_point || (task.mount_id && info->mount_id != task.mount_id) ||
        (!task.mount_id && !info->mount_known)) {
      dir = std::unexpected(std::make_error_code(std::errc::state_not_recoverable));
    }
  }
  // Drop our ref now: the parent fd closes as soon as its last child is open, which keeps the
  // fd count down on wide trees.
  task.parent_dir.reset();
  if (!dir) {
    workers_[worker].errors.push_back(
        {.kind = ErrorKind::read_dir, .dir = task.id, .error = dir.error()});
    finish_dir(worker, task,
               {.id = task.id,
                .parent = task.parent,
                .own = {.allocated = task.self_allocated},
                .name = std::move(task.name),
                .created = task.created,
                .modified = task.modified},
               workers_[worker].files_added);
    return;
  }
  read(worker, std::move(task), std::make_shared<const os::Dir>(std::move(*dir)));
}

Walk::Crossing Walk::cross(std::size_t worker, const DirTask& parent, const os::Dir& dir,
                           const os::Entry& entry, std::optional<os::DirInfo>& dir_info) {
  if (!parent.pinned && !entry.mount_point && entry.dev == parent.identity.dev &&
      cross_->allows(entry.dev))
    return Crossing::same_walk;
  if (!dir_info) {
    const auto info = dir.info();
    if (!info) return Crossing::no;
    dir_info = *info;
  }
  const CrossPoint* point = cross_->find(entry.name, dir_info->dev, dir_info->file_id);
  if (point == nullptr) return Crossing::no;
  if (point->pinned) {
    if (point->parent_mount_id && point->parent_mount_id != dir_info->mount_id) return Crossing::no;
    // A rename of the whole parent preserves its identity and the mount's name.
    if (!point->parent_in_place()) return Crossing::no;
#if defined(__linux__)
    if (entry.dev != point->dev || entry.file_id != point->root_id ||
        (point->mount_id && point->mount_id != entry.mount_id))
      return Crossing::no;
#endif
  }
  const std::string name(entry.name);
  auto mounted = dir.open_at(name.c_str());
  if (!mounted) return Crossing::no;
  const auto info = mounted->info();
  // Another file system is there now.
  if (!info || info->dev != point->dev || info->file_id != point->root_id) return Crossing::no;
  if (point->pinned && point->mount_id && point->mount_id != info->mount_id) return Crossing::no;
#if defined(__linux__)
  if (point->pinned && !mounted->scannable_mount()) return Crossing::no;
#endif
  DirTask task{.name = Name(name),
               .id = next_id_.fetch_add(1),
               .parent = parent.id,
               .track = parent.track,
               .pinned = point->pinned,
               .self_allocated = info->allocated,
               .created = info->created,
               .modified = info->modified,
               .identity = {info->dev, info->file_id},
               .mount_id = info->mount_id};
  workers_[worker].crossed.push_back(task.id);
  // A mount point in a split folder is tracked as any folder there.
  if (parent.key != kNoTrack) {
    apply(tracker_->ask(worker, parent.key, entry, task.id), task);
  }
  if (tracker_ != nullptr) tracker_->counters().submitted(worker, task.track);
  submit_open(worker, std::move(task), std::make_shared<const os::Dir>(std::move(*mounted)));
  return Crossing::entered;
}

void Walk::read(std::size_t worker, DirTask task, std::shared_ptr<const os::Dir> dir) {
  WorkerResults& results = workers_[worker];
  Totals own{.allocated = task.self_allocated};
  std::optional<os::DirInfo> dir_info;
  const std::uint64_t first_file = results.files_added;
  const bool asking = task.key != kNoTrack;
  std::vector<HeldDir> held;
  const auto status =
      dir->read_entries(results.buffer, [&](const std::expected<os::Entry, os::EntryError>& entry) {
        if (!entry) {
          results.errors.push_back({.kind = ErrorKind::entry,
                                    .dir = task.id,
                                    .entry = std::string(entry.error().name),
                                    .error = entry.error().error});
          return;
        }
        if (entry->kind == os::Kind::dir) {
          if (!same_volume(*entry, task.pinned ? task.identity.dev : root_dev_) ||
              (task.pinned && task.mount_id && entry->mount_id != task.mount_id)) {
            const Crossing how =
                cross_ == nullptr ? Crossing::no : cross(worker, task, *dir, *entry, dir_info);
            if (how == Crossing::no) {
              results.skipped.push_back({.dir = task.id,
                                         .name = std::string(entry->name),
                                         .created = entry->created,
                                         .modified = entry->modified,
                                         .identity = {entry->dev, entry->file_id},
                                         .mount_id = entry->mount_id});
              return;
            }
            if (how == Crossing::entered) {
              ++own.dirs;
              return;
            }
          }
          ++own.dirs;
          DirTask child{.name = Name(entry->name),
                        .id = next_id_.fetch_add(1),
                        .parent = task.id,
                        .track = task.track,
                        .pinned = task.pinned,
                        .self_allocated = entry->allocated,
                        .created = entry->created,
                        .modified = entry->modified,
                        .identity = {entry->dev, entry->file_id},
                        .mount_id = task.mount_id,
                        .parent_dir = dir};
#if defined(_WIN32)
          if (!file_mode_) results.identities.folder(child.id, entry->name);
#endif
          if (asking) {
            const TrackAnswer answer = tracker_->ask(worker, task.key, *entry, child.id);
            apply(answer, child);
            held.push_back({.task = std::move(child), .claim = answer.claim});
            return;
          }
          if (task.probe) {
            held.push_back({.task = std::move(child)});
            return;
          }
          // Before the submit: a thief may finish the child before this folder ends.
          if (tracker_ != nullptr) tracker_->counters().submitted(worker, child.track);
          submit(worker, std::move(child));
          return;
        }
        ++own.files;
        if (asking) tracker_->ask(worker, task.key, *entry, kNoTrack);
        if (entry->deferred_size()) {
          Link link{.dir = task.id,
                    .allocated = entry->allocated,
                    .logical = entry->logical,
                    .worker = worker,
                    .clone = entry->clone,
                    .file_id = entry->file_id};
          if (file_mode_) {
            results.add_file(*entry, 0, 0, task.id);
            link.chunk = results.full_chunks.size();
            link.record = results.chunk.records.size() - 1;
          }
          if (entry->link_count > 1) {
            // Record in insertion order, even if the other names are outside the
            // scan or unreadable. The charge is assigned later by add_links().
            if (file_mode_ && entry->kind == os::Kind::file && entry->file_id) {
              results.chunk.hard_links.push_back({static_cast<std::uint32_t>(link.record),
                                                  entry->dev, entry->file_id, entry->logical});
            }
            link.name = entry->name;
            links_.add(entry->dev, entry->file_id, std::move(link));
          } else {
            results.clones.push_back(std::move(link));
          }
          return;
        }
#if defined(_WIN32)
        results.identities.count(own, task.id, entry->allocated, entry->logical);
#else
        own.allocated = saturating_add(own.allocated, entry->allocated);
        own.logical = saturating_add(own.logical, entry->logical);
#endif
        if (file_mode_)
          results.add_file(*entry, entry->allocated, entry->logical, task.id);
#if defined(_WIN32)
        else if (entry->kind == os::Kind::file)
          results.identities.summary(entry->file_id, task.id, entry->name, entry->allocated,
                                     entry->logical);
#endif
      });
  if (!status) {
    results.errors.push_back(
        {.kind = ErrorKind::read_dir, .dir = task.id, .error = status.error()});
  }
#if defined(_WIN32)
  if (!file_mode_) results.identities.end_folder();
#endif
  if (task.probe) split_held(worker, task, own, held);
  if (!held.empty()) submit_held(worker, held);
  finish_dir(worker, task,
             {.id = task.id,
              .parent = task.parent,
              .own = own,
              .name = std::move(task.name),
              .created = task.created,
              .modified = task.modified},
             first_file);
}

void Walk::apply(const TrackAnswer& answer, DirTask& task) {
  task.key = answer.key;
  task.probe = answer.probe;
  if (answer.track != kNoTrack) {
    task.track = answer.track;
    task.tracked = true;
  }
}

// The listing of a probed folder is read: the tracker may split it.
void Walk::split_held(std::size_t worker, DirTask& task, const Totals& own,
                      std::vector<HeldDir>& held) {
  task.key = tracker_->split(worker, task.track, own.files, own.dirs);
  if (task.key == kNoTrack) return;
  for (HeldDir& child : held) {
    const os::Entry entry{.name = child.task.name.view(), .kind = os::Kind::dir};
    const TrackAnswer answer = tracker_->ask(worker, task.key, entry, child.task.id);
    apply(answer, child.task);
    child.claim = answer.claim;
  }
}

// A worker takes the largest outstanding claim first so that a large folder
// deep in the tree can start early. Other folders follow listing order.
void Walk::submit_held(std::size_t worker, std::vector<HeldDir>& held) {
  for (HeldDir& child : held) tracker_->counters().submitted(worker, child.task.track);
  const std::size_t claimed = claimed_.add(held);
  for (HeldDir& child : held) {
    if (child.claim == 0) submit(worker, std::move(child.task));
  }
  for (std::size_t i = 0; i < claimed; ++i) {
    pool_.submit(worker, [this](std::size_t w) {
      if (auto task = claimed_.take_largest()) open_and_read(w, std::move(*task));
    });
  }
}

void Walk::finish_dir(std::size_t worker, const DirTask& task, NodeRecord node,
                      std::uint64_t first_file) {
  if (progress_ != nullptr) {
    progress_->files.fetch_add(node.own.files, std::memory_order_relaxed);
    progress_->dirs.fetch_add(node.own.dirs, std::memory_order_relaxed);
    progress_->allocated.fetch_add(node.own.allocated, std::memory_order_relaxed);
  }
  if (tracker_ != nullptr) {
    // The log and the listing first: a reader that sees the finish sees them.
    const std::uint64_t files = workers_[worker].files_added - first_file;
    tracker_->records().add_dir(worker, {.id = node.id,
                                         .parent = node.parent,
                                         .track = task.track,
                                         .files = static_cast<std::uint32_t>(files),
                                         .first_file = first_file,
                                         .allocated = task.self_allocated});
    if (task.key != kNoTrack) tracker_->listed(worker, task.key);
    TrackCounters& counters = tracker_->counters();
    counters.add_bytes(worker, task.track, node.own.allocated);
    if (task.tracked) tracker_->read_as(task.track, node.id, node.own.files + node.own.dirs);
    counters.finished(worker, task.track, task.tracked);
  }
  node.identity = task.identity;
  workers_[worker].add_node(std::move(node));
}

// A file with several links in the tree counts at the link with the first path, so the tree does
// not depend on which thread came first. Before the roll-up of the totals.
void Walk::add_links(ScanResult& result) {
  const auto credit = [&](const Link& owner) {
    for (Totals* totals : {&result.dirs[owner.dir].own, &result.dirs[owner.dir].total}) {
      totals->allocated = saturating_add(totals->allocated, owner.allocated);
      totals->logical = saturating_add(totals->logical, owner.logical);
    }
    if (!file_mode_) return;
    WorkerResults& worker = workers_[owner.worker];
    FileChunk& chunk =
        owner.chunk < worker.full_chunks.size() ? worker.full_chunks[owner.chunk] : worker.chunk;
    chunk.records[owner.record].allocated = owner.allocated;
    chunk.records[owner.record].logical = owner.logical;
  };
  // Resolve hard links first. A cloned inode can itself have many names.
  for (auto& links : links_.take()) {
    const auto path = [&](const Link& link) { return result.dir_path(link.dir) / link.name; };
    Link& owner = links.size() == 1 ? links.front() : *std::ranges::min_element(links, {}, path);
    if (owner.clone.id)
      workers_[owner.worker].clones.push_back(std::move(owner));
    else
      credit(owner);
  }
  std::vector<Link*> clones;
  for (auto& worker : workers_) {
    for (auto& link : worker.clones) clones.push_back(&link);
  }
  // Divide only among distinct files present in this scan. Give leftover
  // bytes to the lowest file ids, independent of the order of the workers.
  const auto key = [](const Link* link) { return std::pair(link->clone.volume, link->clone.id); };
  std::ranges::sort(clones, [&](const Link* a, const Link* b) {
    return key(a) != key(b) ? key(a) < key(b) : a->file_id < b->file_id;
  });
  for (std::size_t first = 0; first < clones.size();) {
    const Link* base = clones[first];
    std::size_t end = first + 1;
    bool consistent = true;
    while (end < clones.size() && key(clones[end]) == key(base)) {
      const auto* next = clones[end];
      if (next->clone != base->clone || next->logical != base->logical ||
          next->file_id == clones[end - 1]->file_id)
        consistent = false;
      ++end;
    }
    const auto count = end - first;
    const auto bytes = base->clone.bytes;
    for (auto i = first; i < end; ++i) {
      auto& link = *clones[i];
      if (consistent && count > 1 && count <= base->clone.refs) {
        result.shared_clones = true;
        link.allocated = link.allocated - bytes + bytes / count + (i - first < bytes % count);
      }
      credit(link);
    }
    first = end;
  }
}

// Single-threaded, after the pool is done. Ids grow from parent to child, so one pass from the
// highest id down rolls every subtree into its parent.
ScanResult Walk::take_result() {
#if defined(_WIN32)
  os::win::LinkIndex identities;
  for (auto& worker : workers_) identities.append(std::move(worker.identities));
  if (!identities.collect(stop_)) return {};
#endif
  const std::uint32_t count = next_id_.load();
  ScanResult result{.dirs = std::pmr::vector<DirNode>(count, memory_)};
  std::vector<FileChunk> chunks;
  std::vector<RawError> raw_errors;
  std::vector<RawSkip> raw_skipped;
  for (WorkerResults& worker : workers_) {
    for (auto& part : worker.nodes) {
      std::pmr::vector<NodeRecord> records = std::move(part);
      for (NodeRecord& node : records) {
        result.dirs[node.id] = {.parent = node.parent,
                                .name = std::move(node.name),
                                .own = node.own,
                                .total = node.own,
                                .created = node.created,
                                .modified = node.modified,
                                .identity = node.identity};
      }
    }
  }
  add_links(result);
  for (WorkerResults& worker : workers_) {
    std::ranges::move(worker.full_chunks, std::back_inserter(chunks));
    if (!worker.chunk.records.empty()) chunks.push_back(std::move(worker.chunk));
    std::ranges::move(worker.errors, std::back_inserter(raw_errors));
    std::ranges::move(worker.skipped, std::back_inserter(raw_skipped));
    std::ranges::move(worker.crossed, std::back_inserter(result.crossed_mounts));
  }
  if (file_mode_) result.files = std::move(chunks);
#if defined(_WIN32)
  if (!identities.resolve(result, stop_)) return {};
#endif
  for (std::uint32_t id = count - 1; id > 0; --id) {
    result.dirs[result.dirs[id].parent].total.add(result.dirs[id].total);
  }
  // The walk's counters did not yet include deferred sizes on POSIX.
  if (progress_)
    progress_->allocated.store(result.root().total.allocated, std::memory_order_relaxed);

  result.errors.reserve(raw_errors.size());
  for (RawError& error : raw_errors) {
    std::filesystem::path path = result.dir_path(error.dir);
    if (error.kind == ErrorKind::entry) path /= error.entry;
    result.errors.push_back({.kind = error.kind, .path = std::move(path), .error = error.error});
  }
  std::ranges::sort(result.errors, {}, &ScanError::path);
  for (RawSkip& skip : raw_skipped) {
    result.skipped_mounts.push_back({.path = result.dir_path(skip.dir) / skip.name,
                                     .parent = skip.dir,
                                     .name = std::move(skip.name),
                                     .created = skip.created,
                                     .modified = skip.modified,
                                     .identity = skip.identity,
                                     .mount_id = skip.mount_id});
  }
  std::ranges::sort(result.skipped_mounts, {}, &SkippedMount::path);
  return result;
}

}  // namespace

std::expected<ScanResult, std::error_code> scan(const std::filesystem::path& root,
                                                const ScanOptions& options) {
  if (options.stop.stop_requested())
    return std::unexpected(std::make_error_code(std::errc::operation_canceled));
  // The tree is built on this thread after the walk.
  os::run_thread_at_full_speed();
  os::raise_open_files_limit();
  const bool pinned = options.progress && options.progress->opened_mount.has_value();
  auto dir =
      pinned ? std::expected<os::Dir, std::error_code>(std::move(*options.progress->opened_mount))
             : os::Dir::open(root);
  if (!dir) return std::unexpected(dir.error());
  auto info = dir->info();
  if (!info) return std::unexpected(info.error());
  const std::size_t threads =
      options.threads.value_or(0) > 0 ? *options.threads : default_threads();

  Walk walk(options, threads, info->dev);
  // Before the walk and its records go, also when a worker threw: readers of the log end first.
  struct CloseLog {
    Tracker* tracker;
    void close() {
      if (tracker != nullptr) tracker->records().close();
      tracker = nullptr;
    }
    ~CloseLog() { close(); }
  } log{options.tracker};
  std::string fallback;
  using Clock = std::chrono::steady_clock;
  const auto elapsed = [](Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  };
  if (options.diagnostics) *options.diagnostics = {};
  if (!pinned && options.reader == ScanReader::mft) {
#if defined(_WIN32)
    const auto attempt = Clock::now();
    try {
      // Resolve relative CLI paths before binding the request to the selected root.
      std::error_code error;
      const auto resolved = std::filesystem::canonical(root, error);
      auto data = os::win::ntfs_scan(error ? root.generic_string() : resolved.generic_string(),
                                     *info, options);
      if (auto* d = options.diagnostics)
        d->mft_ms = std::max(0.0, elapsed(attempt) - d->approval_ms);
      if (options.stop.stop_requested())
        return std::unexpected(std::make_error_code(std::errc::operation_canceled));
      if (data) {
        data->dirs.front().name = Name(root.generic_string());
        if (options.progress) {
          options.progress->files.store(data->root().total.files, std::memory_order_relaxed);
          options.progress->dirs.store(data->root().total.dirs, std::memory_order_relaxed);
          options.progress->allocated.store(data->root().total.allocated,
                                            std::memory_order_relaxed);
        }
        return std::move(*data);
      }
      fallback = data.error();
    } catch (const std::exception&) {
      if (auto* d = options.diagnostics)
        d->mft_ms = std::max(0.0, elapsed(attempt) - d->approval_ms);
      fallback = "reader_failed";
    }
    if (options.stop.stop_requested())
      return std::unexpected(std::make_error_code(std::errc::operation_canceled));
    // Consent can take time. Do not walk a renamed directory under a new owner's path.
    auto fresh = os::Dir::open(root);
    if (!fresh) return std::unexpected(fresh.error());
    auto now = fresh->info();
    if (!now) return std::unexpected(now.error());
    if (now->dev != info->dev || now->file_id != info->file_id)
      return std::unexpected(std::make_error_code(std::errc::state_not_recoverable));
    dir = std::move(fresh);
    info = std::move(now);
#else
    fallback = "unsupported_platform";
#endif
  }
  const auto walking = options.diagnostics ? Clock::now() : Clock::time_point{};
  walk.run(std::move(*dir), Name(root.generic_string()), *info);
  // take_result() changes file records (hard links) and moves the records away.
  log.close();
  // Some directories were left out: the result is not whole.
  if (options.stop.stop_requested()) {
    return std::unexpected(std::make_error_code(std::errc::operation_canceled));
  }
  auto result = walk.take_result();
  if (options.stop.stop_requested())
    return std::unexpected(std::make_error_code(std::errc::operation_canceled));
  if (options.diagnostics) options.diagnostics->walk_ms = elapsed(walking);
  result.fallback = std::move(fallback);
  return result;
}

}  // namespace maior
