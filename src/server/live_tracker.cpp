#include "server/live_tracker.h"

#include <algorithm>
#include <queue>
#include <utility>

#include "scan/scan.h"

namespace maior::server {

LiveTracker::LiveTracker(std::shared_ptr<const store::Shape> shape, std::uint32_t max_tracks)
    : Tracker(max_tracks), shape_(std::move(shape)) {
  listings_.resize(max_tracks);
  paths_.resize(max_tracks);
  blocks_.assign(max_tracks, kNoBlock);
  keys_.assign(max_tracks, kNoTrack);
  depths_.assign(max_tracks, 0);
  keys_[0] = 0;
  if (shape_ && shape_->blocks.empty()) shape_.reset();
  if (!shape_) return;
  blocks_[0] = 0;
  choose_cells();
}

// From the root, largest first: a folder block is split into its largest children while it is at
// least 1/kSplitShare of the root and the cells stay within kMaxCells.
void LiveTracker::choose_cells() {
  const auto& blocks = shape_->blocks;
  std::vector<std::vector<std::uint32_t>> children(blocks.size());
  for (std::uint32_t b = 1; b < blocks.size(); ++b) {
    if (blocks[b].parent < b) children[blocks[b].parent].push_back(b);
  }
  cells_of_.resize(blocks.size());
  split_blocks_.assign(blocks.size(), false);
  const std::uint64_t least = blocks[0].size / kSplitShare;
  std::priority_queue<std::pair<std::uint64_t, std::uint32_t>> queue;
  queue.emplace(blocks[0].size, 0);
  while (!queue.empty()) {
    const auto [size, block] = queue.top();
    queue.pop();
    if (block != 0 && size < least) break;
    const std::vector<std::uint32_t>& kids = children[block];
    // Inside a protected folder no path has a hash: nothing to match there.
    if (kids.empty() || blocks[kids.front()].hash == 0) continue;
    const std::size_t take = std::min(kids.size(), kSplitChildren);
    if (cells_ + take > kMaxCells) continue;
    split_blocks_[block] = true;
    cells_ += take;
    for (std::size_t i = 0; i < take; ++i) {
      const std::uint32_t kid = kids[i];
      cells_of_[block].push_back(kid);
      by_hash_.emplace(blocks[kid].hash, kid);
      if (blocks[kid].dir) queue.emplace(blocks[kid].size, kid);
    }
  }
}

const std::vector<std::uint32_t>& LiveTracker::cells_of(std::uint32_t block) const {
  static const std::vector<std::uint32_t> none;
  return block < cells_of_.size() ? cells_of_[block] : none;
}

void LiveTracker::prepare(std::size_t workers) { scratch_.resize(workers); }

std::uint32_t LiveTracker::used() const {
  return std::min(next_.load(std::memory_order_relaxed), tracks());
}

std::uint32_t LiveTracker::match(std::uint32_t parent_block, const std::string& path) const {
  if (parent_block == kNoBlock) return kNoBlock;
  const auto found = by_hash_.find(store::path_hash(shape_->salt, path));
  if (found == by_hash_.end() || shape_->blocks[found->second].parent != parent_block) {
    return kNoBlock;
  }
  return found->second;
}

TrackAnswer LiveTracker::track_dir(std::size_t worker, std::uint32_t key, std::string_view name) {
  Listing& listing = listings_[key];
  std::uint32_t block = kNoBlock;
  if (shape_) {
    std::string& path = scratch_[worker];
    path.assign(paths_[key]);
    if (key != 0) path.push_back('/');
    path.append(name);
    block = match(blocks_[key], path);
    if (block == kNoBlock || !shape_->blocks[block].dir) {
      ++listing.left_out;
      return {};
    }
  }
  const std::uint32_t track = next_.fetch_add(1, std::memory_order_relaxed);
  if (track >= tracks()) {
    ++listing.left_out;
    return {};
  }
  blocks_[track] = block;
  depths_[track] = depths_[key] + 1;
  listing.dirs.push_back({.name = std::string(name), .track = track, .block = block});
  TrackAnswer answer{.track = track};
  if (shape_) {
    answer.claim = shape_->blocks[block].size;
    if (split_block(block)) {
      keys_[track] = track;
      paths_[track] = scratch_[worker];
      answer.key = track;
    }
  } else if (key == 0) {
    keys_[track] = track;
    answer.key = track;
  } else if (depths_[track] <= kSplitDepth) {
    answer.probe = true;
  }
  return answer;
}

TrackAnswer LiveTracker::ask(std::size_t worker, std::uint32_t key, const os::Entry& entry,
                             std::uint32_t) {
  if (entry.kind == os::Kind::dir) return track_dir(worker, key, entry.name);
  // The largest files in a heap with the smallest on top. A file with more links counts 0 during
  // the walk, as in the counters: one of its links gets its size after the walk.
  Listing& listing = listings_[key];
  const bool link = entry.deferred_size();
  const std::uint64_t size = link ? 0 : entry.allocated;
  const auto larger = [](const ListedEntry& a, const ListedEntry& b) { return a.size > b.size; };
  std::vector<ListedEntry>& files = listing.files;
  if (files.size() < kListedFiles) {
    files.push_back({.name = std::string(entry.name), .size = size, .link = link});
    std::ranges::push_heap(files, larger);
    return {};
  }
  ++listing.left_out;
  if (size <= files.front().size) return {};
  std::ranges::pop_heap(files, larger);
  files.back() = {.name = std::string(entry.name), .size = size, .link = link};
  std::ranges::push_heap(files, larger);
  return {};
}

// A chain link (a folder and few entries, as `Users`) or a folder rich in folders (as a home or
// `Library`) splits; a folder of many files, or one whose folders would take more than a quarter
// of the tracks left, does not.
std::uint32_t LiveTracker::split(std::size_t, std::uint32_t track, std::uint64_t files,
                                 std::uint64_t dirs) {
  const std::uint64_t entries = files + dirs;
  const bool chain = dirs >= 1 && entries <= 4;
  const bool rich = dirs >= 4 && dirs * 4 >= entries;
  if (!(chain || rich) || dirs > kSplitChildren) return kNoTrack;
  const std::uint32_t taken = std::min(next_.load(std::memory_order_relaxed), tracks());
  if (dirs * 4 > tracks() - taken) return kNoTrack;
  keys_[track] = track;
  return track;
}

void LiveTracker::listed(std::size_t worker, std::uint32_t key) {
  Listing& listing = listings_[key];
  std::ranges::sort(listing.files, std::ranges::greater{}, &ListedEntry::size);
  if (!shape_) return;
  std::string& path = scratch_[worker];
  for (ListedEntry& file : listing.files) {
    path.assign(paths_[key]);
    if (key != 0) path.push_back('/');
    path.append(file.name);
    file.block = match(blocks_[key], path);
    if (file.block != kNoBlock && shape_->blocks[file.block].dir) file.block = kNoBlock;
  }
}

void LiveTracker::ending(const ScanResult& result) {
  if (!result.files) return;
#if defined(_WIN32)
  // Windows learns about repeated IDs after publishing the live listings.
  // Revisit only those records, without changing a listing a reader may hold.
  if (std::ranges::any_of(*result.files, [](const auto& c) { return !c.hard_links.empty(); })) {
    std::unordered_map<std::uint32_t, std::uint32_t> shown;
    for (std::uint32_t track = 0; track < used(); ++track) {
      if (!listings_[track].files.empty()) shown.emplace(dir_of(track), track);
    }
    for (const auto& chunk : *result.files) {
      for (const auto& link : chunk.hard_links) {
        const auto& record = chunk.records[link.record];
        const auto found = shown.find(record.parent);
        if (found == shown.end()) continue;
        const auto track = found->second;
        const auto& files = listings_[track].files;
        const auto item = std::ranges::find(files, chunk.name(record), &ListedEntry::name);
        if (item == files.end() || item->size == record.allocated) continue;
        auto& sizes = final_sizes_[track];
        if (sizes.empty()) {
          for (const auto& file : files) sizes.push_back(file.size);
        }
        sizes[static_cast<std::size_t>(item - files.begin())] = record.allocated;
      }
    }
  }
#else
  // POSIX defers both hard links and APFS clones. A clone with a single
  // name has no hard-link record, even when other files have several.
  struct Links {
    std::uint32_t track = 0;
    std::vector<std::size_t> files;  // the links among the files of its listing
  };
  std::vector<Links> links;
  std::vector<std::uint32_t> links_of(result.dirs.size(), kNoTrack);
  for (std::uint32_t track = 0; track < used(); ++track) {
    const std::vector<ListedEntry>& files = listings_[track].files;
    Links found{.track = track};
    for (std::size_t i = 0; i < files.size(); ++i) {
      if (files[i].link) found.files.push_back(i);
    }
    if (found.files.empty() || dir_of(track) >= links_of.size()) continue;
    links_of[dir_of(track)] = static_cast<std::uint32_t>(links.size());
    std::vector<std::uint64_t>& sizes = final_sizes_[track];
    for (const ListedEntry& file : files) sizes.push_back(file.size);
    links.push_back(std::move(found));
  }
  if (links.empty()) return;
  // Rare: a link in the root or a top folder. One pass over the file records.
  for (const FileChunk& chunk : *result.files) {
    for (const FileRecord& record : chunk.records) {
      const std::uint32_t at = links_of[record.parent];
      if (at == kNoTrack) continue;
      const Links& in = links[at];
      const std::vector<ListedEntry>& files = listings_[in.track].files;
      for (const std::size_t i : in.files) {
        if (files[i].name == chunk.name(record)) final_sizes_[in.track][i] = record.allocated;
      }
    }
  }
#endif
}

std::uint64_t LiveTracker::final_size(std::uint32_t track, std::size_t file) const {
  const auto found = final_sizes_.find(track);
  if (found != final_sizes_.end()) return found->second[file];
  return listings_[track].files[file].size;
}

}  // namespace maior::server
