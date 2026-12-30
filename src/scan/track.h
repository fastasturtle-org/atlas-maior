#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "scan/entry.h"
#include "scan/records.h"

namespace maior {

struct ScanResult;

inline constexpr std::uint32_t kNoTrack = 0xffffffff;

// What a tracker says of one entry of a folder it asks about.
struct TrackAnswer {
  std::uint32_t track = kNoTrack;  // a child folder with a track of its own
  std::uint32_t key = kNoTrack;    // a child folder whose entries the tracker asks about too
  bool probe = false;              // a tracked child folder that may split once it is listed
  std::uint64_t claim = 0;         // its size in the tree before; the walk reads larger ones first
};

struct TrackSample {
  std::uint64_t bytes = 0;  // below the folder, not below a deeper tracked folder
  std::uint64_t submitted = 0;
  std::uint64_t finished = 0;
  bool listed = false;  // the folder's own listing is read

  // The folder and every folder below it that has no track of its own are read.
  [[nodiscard]] bool done() const { return submitted > 0 && finished == submitted; }
};

// The counters of the tracked folders of a running scan, one row per worker. A worker writes only
// its own row, with plain stores (each counter has one writer); any thread may read.
class TrackCounters {
 public:
  TrackCounters(std::size_t workers, std::uint32_t tracks);

  void add_bytes(std::size_t worker, std::uint32_t track, std::uint64_t bytes);
  void submitted(std::size_t worker, std::uint32_t track);
  void finished(std::size_t worker, std::uint32_t track, bool listed);

  // The finished counts are read first, with acquire: once a folder's finish is seen, its
  // submitted children and everything the walk wrote before that finish are seen too.
  void sample(std::span<TrackSample> out) const;
  [[nodiscard]] TrackSample sample(std::uint32_t track) const;

 private:
  struct Row {
    std::unique_ptr<std::atomic<std::uint64_t>[]> bytes;
    std::unique_ptr<std::atomic<std::uint64_t>[]> submitted;
    std::unique_ptr<std::atomic<std::uint64_t>[]> finished;
    std::unique_ptr<std::atomic<std::uint8_t>[]> listed;
  };

  std::uint32_t tracks_;
  std::vector<Row> rows_;
};

// Tracked folders of a scan, for the live map. The walk counts per track in the worker's row of the
// counters; track 0 is the root. It asks the tracker about the entries of the folders that the
// tracker gave a key (the root has key 0), and keeps a log of its records that readers may use
// below a folder that reads as done. A folder with `probe` holds back its folders until its listing
// is read; then split() may give it a key, and the walk asks about each held folder.
class Tracker {
 public:
  explicit Tracker(std::uint32_t tracks);
  Tracker(const Tracker&) = delete;
  Tracker& operator=(const Tracker&) = delete;
  virtual ~Tracker() = default;

  [[nodiscard]] std::uint32_t tracks() const { return tracks_; }

  // One entry of the folder of the key, on the worker that lists it. `dir`: the id that a folder
  // entry gets in the scan result (kNoTrack for other entries).
  virtual TrackAnswer ask(std::size_t worker, std::uint32_t key, const os::Entry& entry,
                          std::uint32_t dir) = 0;
  // The worker has read the whole listing of the folder of the key; before its finish is counted.
  virtual void listed(std::size_t /*worker*/, std::uint32_t /*key*/) {}
  // The listing of a probed folder is read: a key when its folders become tracks, else kNoTrack.
  virtual std::uint32_t split(std::size_t /*worker*/, std::uint32_t /*track*/,
                              std::uint64_t /*files*/, std::uint64_t /*dirs*/) {
    return kNoTrack;
  }

  // The walk calls these.
  void begin(std::size_t workers);
  [[nodiscard]] TrackCounters& counters() { return *counters_; }
  [[nodiscard]] RecordLog& records() { return *records_; }
  // A tracked folder is finished: its scan id and the entries of its own listing.
  void read_as(std::uint32_t track, std::uint32_t dir, std::uint64_t entries) {
    dirs_[track] = dir;
    entries_[track] = entries;
  }
  // After the walk, before the tree is built: the total of each started track from the result.
  void end(const ScanResult& result);
  [[nodiscard]] bool ended() const { return ended_.load(std::memory_order_acquire); }

  // Any thread. False before the walk began; then the counters of the first out.size() tracks.
  bool sample(std::span<TrackSample> out) const;
  [[nodiscard]] TrackSample sample(std::uint32_t track) const;
  // The scan id of a tracked folder; read it only after a sample saw the track listed.
  [[nodiscard]] std::uint32_t dir_of(std::uint32_t track) const { return dirs_[track]; }
  [[nodiscard]] std::uint64_t entries_of(std::uint32_t track) const { return entries_[track]; }
  // Null before the walk began.
  [[nodiscard]] const RecordLog* log() const;
  // Empty until end(); then the total bytes below each track, 0 for one that never started.
  [[nodiscard]] std::span<const std::uint64_t> totals() const;

 protected:
  virtual void prepare(std::size_t /*workers*/) {}
  // In end(), before the end is seen: the walk and its workers are done.
  virtual void ending(const ScanResult& /*result*/) {}

 private:
  const std::uint32_t tracks_;
  std::unique_ptr<TrackCounters> counters_;
  std::unique_ptr<RecordLog> records_;
  std::atomic<bool> begun_{false};
  std::vector<std::uint32_t> dirs_;  // scan dir id of each track; written before its finish
  std::vector<std::uint64_t> entries_;
  std::vector<std::uint64_t> totals_;
  std::atomic<bool> ended_{false};
};

}  // namespace maior
