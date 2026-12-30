#include "scan/scan.h"

#include <algorithm>
#include <compare>
#include <cstring>
#include <functional>
#include <queue>
#include <ranges>
#include <thread>
#include <tuple>

#include "scan/os.h"
#include "util/saturate.h"

namespace maior {

std::size_t default_threads() {
  const std::size_t cores = os::performance_cores().value_or(
      std::max<std::size_t>(std::thread::hardware_concurrency(), 1));
  return std::clamp<std::size_t>(cores, 1, kMaxDefaultThreads);
}

void Totals::add(const Totals& other) {
  allocated = saturating_add(allocated, other.allocated);
  logical = saturating_add(logical, other.logical);
  files += other.files;
  dirs += other.dirs;
}

Name::Name(std::string_view text)
    : data_(std::make_unique<char[]>(text.size() + 1)),
      size_(static_cast<std::uint32_t>(text.size())) {
  std::memcpy(data_.get(), text.data(), text.size());
}

Name::Name(const Name& other) : Name(other.view()) {}

Name& Name::operator=(const Name& other) {
  if (this != &other) *this = Name(other.view());
  return *this;
}

std::string_view FileChunk::name(const FileRecord& record) const {
  const std::string_view rest = std::string_view(names).substr(record.name_offset);
  return rest.substr(0, rest.find('\0'));
}

std::filesystem::path ScanResult::dir_path(std::uint32_t id) const {
  std::vector<std::string_view> parts;
  for (std::uint32_t current = id; current != kNoParent; current = dirs[current].parent) {
    parts.push_back(dirs[current].name.view());
  }
  std::filesystem::path path;
  for (const std::string_view part : std::views::reverse(parts)) path /= part;
  return path;
}

std::vector<std::uint32_t> ScanResult::children(std::uint32_t id) const {
  std::vector<std::uint32_t> ids;
  for (std::uint32_t child = 0; child < dirs.size(); ++child) {
    if (dirs[child].parent == id) ids.push_back(child);
  }
  std::ranges::sort(ids, [this](std::uint32_t a, std::uint32_t b) {
    const DirNode& left = dirs[a];
    const DirNode& right = dirs[b];
    if (left.total.allocated != right.total.allocated) {
      return left.total.allocated > right.total.allocated;
    }
    return left.name.view() < right.name.view();
  });
  return ids;
}

std::size_t ScanResult::file_count() const {
  if (!files) return 0;
  std::size_t count = 0;
  for (const FileChunk& chunk : *files) count += chunk.records.size();
  return count;
}

std::vector<FileInfo> ScanResult::largest_files(std::size_t count) const {
  if (!files || count == 0) return {};
  struct Candidate {
    std::uint64_t allocated;
    std::size_t chunk;
    std::size_t record;
    auto operator<=>(const Candidate&) const = default;
  };
  // Top-N with a min-heap: the smallest file kept so far is the first to go.
  std::priority_queue<Candidate, std::vector<Candidate>, std::greater<>> best;
  for (std::size_t c = 0; c < files->size(); ++c) {
    const auto& records = (*files)[c].records;
    for (std::size_t r = 0; r < records.size(); ++r) {
      const Candidate candidate{records[r].allocated, c, r};
      if (best.size() < count) {
        best.push(candidate);
      } else if (candidate.allocated > best.top().allocated) {
        best.pop();
        best.push(candidate);
      }
    }
  }
  std::vector<Candidate> sorted;
  sorted.reserve(best.size());
  for (; !best.empty(); best.pop()) sorted.push_back(best.top());
  std::ranges::sort(sorted, [](const Candidate& a, const Candidate& b) {
    if (a.allocated != b.allocated) return a.allocated > b.allocated;
    return std::tie(a.chunk, a.record) < std::tie(b.chunk, b.record);
  });

  std::vector<FileInfo> result;
  result.reserve(sorted.size());
  for (const Candidate& candidate : sorted) {
    const FileChunk& chunk = (*files)[candidate.chunk];
    const FileRecord& record = chunk.records[candidate.record];
    result.push_back(FileInfo{
        .path = dir_path(record.parent) / chunk.name(record),
        .allocated = candidate.allocated,
    });
  }
  return result;
}

}  // namespace maior
