#include "scan/records.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace maior {
namespace {

constexpr std::size_t kBlock = 16 * 1024;  // folders in one block: 512 KiB
constexpr std::size_t kMaxBlocks = 4096;   // 67 million folders a worker
constexpr std::size_t kMaxChunks = 16 * 1024;

}  // namespace

RecordLog::RecordLog(std::size_t workers, std::uint32_t tracks)
    : workers_(workers), tracks_(tracks), parts_(std::make_unique<Part[]>(workers)) {
  for (std::size_t w = 0; w < workers; ++w) {
    parts_[w].blocks = std::make_unique<std::unique_ptr<LoggedDir[]>[]>(kMaxBlocks);
    parts_[w].chunk_list = std::make_unique<Chunk[]>(kMaxChunks);
    parts_[w].last = std::make_unique<std::atomic<std::uint32_t>[]>(tracks);
  }
}

RecordLog::~RecordLog() = default;

void RecordLog::file_chunk(std::size_t worker, std::uint64_t first, const FileRecord* records,
                           std::size_t capacity, const char* names) {
  Part& part = parts_[worker];
  const std::uint32_t count = part.chunks.load(std::memory_order_relaxed);
  if (count == kMaxChunks) {
    full_.store(true, std::memory_order_release);
    return;
  }
  part.chunk_list[count] = {
      .first = first, .records = records, .capacity = capacity, .names = names};
  part.chunks.store(count + 1, std::memory_order_release);
}

void RecordLog::add_dir(std::size_t worker, const LoggedDir& dir) {
  Part& part = parts_[worker];
  const std::uint64_t count = part.dirs.load(std::memory_order_relaxed);
  const std::size_t block = count / kBlock;
  if (block == kMaxBlocks || dir.track >= tracks_) {
    full_.store(true, std::memory_order_release);
    return;
  }
  if (count % kBlock == 0) part.blocks[block] = std::make_unique<LoggedDir[]>(kBlock);
  std::atomic<std::uint32_t>& last = part.last[dir.track];
  LoggedDir& logged = part.blocks[block][count % kBlock];
  logged = dir;
  logged.prev = last.load(std::memory_order_relaxed);
  part.dirs.store(count + 1, std::memory_order_release);
  last.store(static_cast<std::uint32_t>(count + 1), std::memory_order_release);
}

void RecordLog::close() {
  const std::unique_lock lock(mutex_);
  closed_ = true;
}

bool RecordLog::read(FunctionRef<void(const RecordLog&)> reader) const {
  const std::shared_lock lock(mutex_);
  if (closed_ || full_.load(std::memory_order_acquire)) return false;
  reader(*this);
  // A record dropped while the reader ran may belong to what it read.
  return !full_.load(std::memory_order_acquire);
}

void RecordLog::dirs_of(std::uint32_t track,
                        FunctionRef<bool(std::size_t, const LoggedDir&)> visit) const {
  if (track >= tracks_) return;
  for (std::size_t w = 0; w < workers_; ++w) {
    const Part& part = parts_[w];
    for (std::uint32_t at = part.last[track].load(std::memory_order_acquire); at != 0;) {
      const LoggedDir& dir = part.blocks[(at - 1) / kBlock][(at - 1) % kBlock];
      if (!visit(w, dir)) return;
      at = dir.prev;
    }
  }
}

bool RecordLog::files(std::size_t worker, const LoggedDir& dir,
                      FunctionRef<void(const FileRecord&, std::string_view)> visit) const {
  if (dir.files == 0) return true;
  const Part& part = parts_[worker];
  // The chunks of a folder's files were published before the folder.
  const std::uint32_t count = part.chunks.load(std::memory_order_acquire);
  const Chunk* chunks = part.chunk_list.get();
  // The last chunk that starts at or before the first file.
  const auto after =
      std::upper_bound(chunks, chunks + count, dir.first_file,
                       [](std::uint64_t at, const Chunk& c) { return at < c.first; });
  if (after == chunks) return false;
  auto c = static_cast<std::size_t>(after - chunks) - 1;
  const std::uint64_t last = dir.first_file + dir.files;
  for (std::uint64_t at = dir.first_file; at < last; ++at) {
    while (c + 1 < count && chunks[c + 1].first <= at) ++c;
    if (at - chunks[c].first >= chunks[c].capacity) return false;
    const FileRecord& record = chunks[c].records[at - chunks[c].first];
    const char* name = chunks[c].names + record.name_offset;
    visit(record, std::string_view(name, std::strlen(name)));
  }
  return true;
}

}  // namespace maior
