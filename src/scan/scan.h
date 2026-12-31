#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <memory>
#include <memory_resource>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "scan/cross.h"
#include "scan/listing_reasons.h"
#include "scan/os.h"
#include "util/file_identity.h"
#include "util/unix_time.h"

namespace maior {

inline constexpr std::uint32_t kNoParent = std::numeric_limits<std::uint32_t>::max();

// Warm scans on an M3 Max, median of 5: 6.4M entries 6/8/10/12 threads 19.3/19.2/22.6/32.6 s;
// 3.1M entries 18.1/16.1/15.4/17.0 s. Past 8, system time climbs (kernel lock contention).
inline constexpr std::size_t kMaxDefaultThreads = 8;

[[nodiscard]] std::size_t default_threads();

class Tracker;

// Grows while the scan runs, one update per directory. Read it from any thread.
struct ScanProgress {
  std::atomic<std::uint64_t> files{0};
  std::atomic<std::uint64_t> dirs{0};
  std::atomic<std::uint64_t> allocated{0};
  // Set before the scan starts: the tracked folders of the live map (scan/track.h).
  Tracker* tracker = nullptr;
  // A partial scan consumes this checked handle instead of reopening its path.
  std::optional<os::Dir> opened_mount;
  // Full rescans also enter these exact mounts for this session.
  std::vector<CrossPoint> added_mounts;
};

enum class ScanReader { walk, mft };

// Optional, synchronous counters for a local diagnostic run. No names or file IDs.
struct ScanDiagnostics {
  double approval_ms = 0;
  double mft_ms = 0;
  double table_ms = 0;
  double index_ms = 0;
  double scope_ms = 0;
  double walk_ms = 0;
  std::uint64_t indexed_dirs = 0;
  std::uint64_t listed_dirs = 0;
  std::uint64_t denied_dirs = 0;
  ListingBreakdown listings{};
  std::string_view stage = "none";
  std::string_view layout = "unknown";
};

struct ScanOptions {
  std::optional<std::size_t> threads;  // empty or 0: default_threads()
  bool file_mode = false;
  std::size_t buffer_size = 64 * 1024;
  ScanProgress* progress = nullptr;
  // For the big arrays of the result and of the walk; empty: the default resource.
  std::pmr::memory_resource* memory = nullptr;
  // Checked before each directory; a stopped scan fails with operation_canceled.
  std::stop_token stop;
  // Mount points to enter (plan_crossings); the others are not entered.
  const CrossPlan* cross = nullptr;
  // Asked about the entries of tracked folders only; without it the walk keeps no counters.
  Tracker* tracker = nullptr;
  ScanReader reader = ScanReader::walk;
  ScanDiagnostics* diagnostics = nullptr;
  bool no_mft_timeout = false;
};

// Hard links count once, at the link with the first path. dirs doesn't include the directory
// itself.
struct Totals {
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;

  void add(const Totals& other);
  bool operator==(const Totals&) const = default;
};

// NUL-terminated name in 16 bytes.
class Name {
 public:
  Name() = default;
  explicit Name(std::string_view text);
  Name(const Name& other);
  Name& operator=(const Name& other);
  Name(Name&&) noexcept = default;
  Name& operator=(Name&&) noexcept = default;
  ~Name() = default;

  [[nodiscard]] std::string_view view() const { return {c_str(), size_}; }
  [[nodiscard]] const char* c_str() const { return data_ ? data_.get() : ""; }

 private:
  std::unique_ptr<char[]> data_;
  std::uint32_t size_ = 0;
};

struct DirNode {
  std::uint32_t parent = kNoParent;
  Name name;   // for the root: the path given to the scan
  Totals own;  // the directory itself and its direct entries
  Totals total;
  UnixTime created = kNoTime;  // of the directory itself
  UnixTime modified = kNoTime;
  os::FileIdentity identity;
};

struct FileRecord {
  std::uint64_t allocated = 0;  // 0 for every link but the one with the first path
  std::uint64_t logical = 0;    // the same
  std::uint32_t parent = 0;
  std::uint32_t name_offset = 0;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
};

// POSIX reports the link count even for a single visible name. Windows finds repeated IDs.
// The tree charges a single name but must still check the real length at every link.
struct HardLinkRecord {
  std::uint32_t record;
  std::int32_t dev;
  std::uint64_t file_id;
  std::uint64_t logical;
};

struct FileChunk {
  FileChunk() = default;
  explicit FileChunk(std::pmr::memory_resource* memory) : records(memory), names(memory) {}

  std::pmr::vector<FileRecord> records;
  std::pmr::string names;                  // NUL-separated
  std::vector<HardLinkRecord> hard_links;  // sorted by record, including the owner

  [[nodiscard]] std::string_view name(const FileRecord& record) const;
};

enum class ErrorKind { read_dir, entry };

struct ScanError {
  ErrorKind kind = ErrorKind::read_dir;
  std::filesystem::path path;
  std::error_code error;
};

struct FileInfo {
  std::filesystem::path path;
  std::uint64_t allocated = 0;

  bool operator==(const FileInfo&) const = default;
};

// A directory on another file system that the scan did not enter.
struct SkippedMount {
  std::filesystem::path path;
  std::uint32_t parent = 0;
  std::string name;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  os::FileIdentity identity;
  std::uint64_t mount_id = 0;

  bool operator==(const SkippedMount&) const = default;
};

struct ScanResult {
  std::pmr::vector<DirNode> dirs;  // root first; a parent always comes before its children
  std::optional<std::vector<FileChunk>> files;
  std::vector<ScanError> errors;
  std::vector<SkippedMount> skipped_mounts;   // by path
  std::vector<std::uint32_t> crossed_mounts;  // directory IDs actually entered by --cross
  ScanReader reader = ScanReader::walk;
  std::string fallback;        // short code when the requested reader was unavailable
  bool shared_clones = false;  // full clone allocation shared across files in this scan
  double approval_ms = 0;      // time spent waiting for Windows elevation

  [[nodiscard]] const DirNode& root() const { return dirs.front(); }
  [[nodiscard]] std::filesystem::path dir_path(std::uint32_t id) const;
  // Largest size on disk first.
  [[nodiscard]] std::vector<std::uint32_t> children(std::uint32_t id) const;
  [[nodiscard]] std::size_t file_count() const;
  [[nodiscard]] std::vector<FileInfo> largest_files(std::size_t count) const;
};

// Only an unopenable root or a stop request fails the call; everything else ends up in
// result.errors. What a worker throws (std::bad_alloc) is thrown here again.
[[nodiscard]] std::expected<ScanResult, std::error_code> scan(const std::filesystem::path& root,
                                                              const ScanOptions& options);

}  // namespace maior
