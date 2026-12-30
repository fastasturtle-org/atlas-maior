#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <semaphore>
#include <stop_token>

#include "api/backend.h"
#include "server/live_items.h"
#include "server/live_tracker.h"

namespace maior::server {

inline constexpr std::chrono::milliseconds kLiveSnapshotGap{500};
inline constexpr std::ptrdiff_t kFolderMaps = 4;  // inner maps laid out at a time

// The live map of one scan for the routes: the cells from the counters of the walk, read at most
// every 500 ms, and the inner maps of read folders. Safe from many threads.
class LiveMap {
 public:
  // `total`: the size of the whole scan when known before the end (a volume root).
  LiveMap(std::shared_ptr<LiveTracker> tracker, std::optional<std::uint64_t> total);
  LiveMap(const LiveMap&) = delete;
  LiveMap& operator=(const LiveMap&) = delete;
  ~LiveMap();

  // A first run: the quick pass of two levels runs beside the walk, and answers wait for its
  // counts until its budget from now has passed.
  void start_quick_pass(std::filesystem::path root);
  void set_counts(std::shared_ptr<const QuickCounts> counts);

  api::LiveMapStatus status(std::chrono::steady_clock::time_point now);
  api::ScanMap map(std::chrono::steady_clock::time_point now);
  // busy when kFolderMaps inner maps are being laid out: the request does not wait.
  std::expected<api::FolderMap, api::FolderRefusal> folder(
      std::int64_t id, double width, double height, std::chrono::steady_clock::time_point now);

 private:
  // What the quick pass leaves. The pass runs detached and writes only here: a listing that
  // hangs (a dead network share) then holds neither the end of the scan nor the exit.
  struct Quick {
    std::mutex mutex;
    std::condition_variable done_cv;
    std::shared_ptr<const QuickCounts> counts;
    bool done = false;
  };

  void refresh(std::chrono::steady_clock::time_point now);
  void wait_for_counts();
  void take_counts();

  std::shared_ptr<LiveTracker> tracker_;
  const std::optional<std::uint64_t> total_;
  std::mutex mutex_;
  LiveItems items_;
  api::ScanMap answer_;
  std::uint64_t key_ = 0;  // of the sizes and states of the answer
  std::uint64_t revision_ = 0;
  std::chrono::steady_clock::time_point read_at_{};
  bool read_ = false;
  std::counting_semaphore<kFolderMaps> folders_{kFolderMaps};
  std::shared_ptr<Quick> quick_;  // set before the map is shared, then only read
  std::chrono::steady_clock::time_point quick_until_{};
  bool counted_ = false;  // under mutex_: the counts of the pass are in the items
  std::stop_source quick_stop_;
};

}  // namespace maior::server
