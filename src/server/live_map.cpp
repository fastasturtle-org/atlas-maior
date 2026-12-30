#include "server/live_map.h"

#include <system_error>
#include <thread>

#include "server/live_folder.h"

namespace maior::server {
namespace {

// FNV-1a over what the page draws: ids, sizes, counted bytes and states.
std::uint64_t key_of(const api::ScanMap& map) {
  std::uint64_t key = 14695981039346656037ULL;
  const auto mix = [&](std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
      key = (key ^ ((value >> (8 * i)) & 0xff)) * 1099511628211ULL;
    }
  };
  for (const api::LiveItem& cell : map.cells) {
    mix(static_cast<std::uint64_t>(cell.id));
    mix(cell.size);
    mix(cell.counted);
    mix(cell.state);
  }
  return key;
}

}  // namespace

LiveMap::LiveMap(std::shared_ptr<LiveTracker> tracker, std::optional<std::uint64_t> total)
    : tracker_(std::move(tracker)), total_(total), items_(tracker_) {}

LiveMap::~LiveMap() { quick_stop_.request_stop(); }

void LiveMap::start_quick_pass(std::filesystem::path root) {
  auto quick = std::make_shared<Quick>();
  try {
    std::thread([quick, root = std::move(root), stop = quick_stop_.get_token()] {
      auto counts = std::make_shared<const QuickCounts>(quick_pass(root, kQuickPassBudget, stop));
      {
        const std::lock_guard lock(quick->mutex);
        quick->counts = std::move(counts);
        quick->done = true;
      }
      quick->done_cv.notify_all();
    }).detach();
  } catch (const std::system_error&) {
    return;  // no thread: the map has no counts
  }
  quick_ = std::move(quick);
  quick_until_ =
      std::chrono::steady_clock::now() + kQuickPassBudget + std::chrono::milliseconds(50);
}

void LiveMap::set_counts(std::shared_ptr<const QuickCounts> counts) {
  const std::lock_guard lock(mutex_);
  items_.set_counts(std::move(counts));
  counted_ = true;
  read_ = false;
}

void LiveMap::wait_for_counts() {
  if (!quick_) return;
  std::unique_lock lock(quick_->mutex);
  quick_->done_cv.wait_until(lock, quick_until_, [this] { return quick_->done; });
}

// Under mutex_.
void LiveMap::take_counts() {
  if (!quick_ || counted_) return;
  const std::lock_guard lock(quick_->mutex);
  if (!quick_->done) return;
  items_.set_counts(quick_->counts);
  counted_ = true;
  read_ = false;
}

void LiveMap::refresh(std::chrono::steady_clock::time_point now) {
  take_counts();
  // The root listing comes at once: until it is in, each request reads again.
  const bool end = tracker_->ended() && !answer_.final;
  if (read_ && now - read_at_ < kLiveSnapshotGap && !end && items_.rooted()) return;
  read_ = true;
  read_at_ = now;
  api::ScanMap next = items_.build();
  next.total = total_;
  const std::uint64_t key = key_of(next);
  if (revision_ == 0 || key != key_ || next.final != answer_.final) ++revision_;
  key_ = key;
  answer_ = std::move(next);
  answer_.revision = revision_;
}

api::LiveMapStatus LiveMap::status(std::chrono::steady_clock::time_point now) {
  const std::lock_guard lock(mutex_);
  refresh(now);
  return {.revision = revision_, .final = answer_.final};
}

api::ScanMap LiveMap::map(std::chrono::steady_clock::time_point now) {
  wait_for_counts();
  const std::lock_guard lock(mutex_);
  refresh(now);
  return answer_;
}

std::expected<api::FolderMap, api::FolderRefusal> LiveMap::folder(
    std::int64_t id, double width, double height, std::chrono::steady_clock::time_point now) {
  std::uint32_t track = kNoTrack;
  {
    const std::lock_guard lock(mutex_);
    refresh(now);
    track = items_.track_of(id);
  }
  if (track == kNoTrack) return std::unexpected(api::FolderRefusal::not_read);
  if (!folders_.try_acquire()) return std::unexpected(api::FolderRefusal::busy);
  struct Slot {
    std::counting_semaphore<kFolderMaps>& slots;
    ~Slot() { slots.release(); }
  } slot{folders_};
  auto map = folder_map(*tracker_, track, width, height);
  if (!map) return std::unexpected(map.error());
  map->id = id;
  return std::move(*map);
}

}  // namespace maior::server
