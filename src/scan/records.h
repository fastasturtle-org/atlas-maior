#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <string_view>

#include "scan/scan.h"
#include "util/function_ref.h"

namespace maior {

// One folder that a worker finished, as the record log keeps it.
struct LoggedDir {
  std::uint32_t id = 0;
  std::uint32_t parent = kNoParent;
  std::uint32_t track = 0;  // the nearest tracked folder at or above it
  std::uint32_t files = 0;  // its file records, from first_file on in the records of its worker
  std::uint64_t first_file = 0;
  std::uint64_t allocated = 0;  // of the folder itself
  std::uint32_t prev = 0;       // set by the log: 1 + the index of the folder before it of the
                                // same track and worker; 0 for none
};

// The records of a running walk that another thread may read: the folders each worker finished,
// in blocks that never move, and where the file chunks of each worker are (their records and
// names never move either: the walk gives each chunk a fixed capacity). Each worker writes only
// its own part and publishes a count with release; a reader loads it with acquire and reads below
// it. A reader learns that the part below a folder is whole from the counters of the tracker.
// The folders of each track form a list per worker, so a reader visits only the tracks it asks.
class RecordLog {
 public:
  RecordLog(std::size_t workers, std::uint32_t tracks);
  RecordLog(const RecordLog&) = delete;
  RecordLog& operator=(const RecordLog&) = delete;
  ~RecordLog();

  // The worker, before the first record of a new file chunk of `capacity` records. `first`: the
  // number of file records the worker wrote before this chunk.
  void file_chunk(std::size_t worker, std::uint64_t first, const FileRecord* records,
                  std::size_t capacity, const char* names);
  // The worker, when a folder is finished, after its file records.
  void add_dir(std::size_t worker, const LoggedDir& dir);
  // The walk, when its workers are done and before their records go: waits for readers.
  void close();

  // Calls the reader under a shared lock; false when the log is closed or too full.
  bool read(FunctionRef<void(const RecordLog&)> reader) const;
  // Only inside read(): the folders of the track logged so far, with their worker, until the
  // visit gives false.
  void dirs_of(std::uint32_t track,
               FunctionRef<bool(std::size_t worker, const LoggedDir&)> visit) const;
  // Only inside read(), for a folder that dirs_of() gave. False when a record of the folder is
  // past the chunks the log has (it was full).
  bool files(std::size_t worker, const LoggedDir& dir,
             FunctionRef<void(const FileRecord&, std::string_view name)> visit) const;

 private:
  struct Chunk {
    std::uint64_t first = 0;
    const FileRecord* records = nullptr;
    std::size_t capacity = 0;
    const char* names = nullptr;
  };
  struct alignas(128) Part {
    std::atomic<std::uint64_t> dirs{0};
    std::atomic<std::uint32_t> chunks{0};
    std::unique_ptr<std::unique_ptr<LoggedDir[]>[]> blocks;
    std::unique_ptr<Chunk[]> chunk_list;
    // By track: the `prev` of the next folder of that track.
    std::unique_ptr<std::atomic<std::uint32_t>[]> last;
  };

  std::size_t workers_;
  std::uint32_t tracks_;
  std::unique_ptr<Part[]> parts_;
  std::atomic<bool> full_{false};
  mutable std::shared_mutex mutex_;
  bool closed_ = false;
};

}  // namespace maior
