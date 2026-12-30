#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "scan/track.h"
#include "store/shape.h"

namespace maior::server {

inline constexpr std::uint32_t kMaxTracks = 8192;
inline constexpr std::uint32_t kNoBlock = 0xffffffff;
// The largest files that the listing of a folder keeps; the others count in its rest.
inline constexpr std::size_t kListedFiles = 200;
// With a shape: a block of at least 1/150 of the root (about 6,800 px² of a 1280 x 800 sheet) is
// split into its children, the largest, while the cells stay at most 1,500. A split folder has at
// most 199 cells and its rest: the cap of 200 children never folds a cell away, so the cells of a
// folder do not change while sizes grow.
inline constexpr std::uint64_t kSplitShare = 150;
inline constexpr std::size_t kSplitChildren = 199;
inline constexpr std::size_t kMaxCells = 1500;
// A first run splits a folder by its listing down to this depth, so cells reach depth 5.
inline constexpr std::uint32_t kSplitDepth = 4;

struct ListedEntry {
  std::string name;
  std::uint64_t size = 0;          // a file: its size on disk; 0 for a file with more links
  bool link = false;               // a file with more than one link
  std::uint32_t track = kNoTrack;  // a folder: its track
  std::uint32_t block = kNoBlock;  // the block of the tree before with the same path hash
};

// What the walk found in a split folder: its folders with a track, and its largest files, largest
// first.
struct Listing {
  std::vector<ListedEntry> dirs;
  std::vector<ListedEntry> files;
  std::uint64_t left_out = 0;  // files beyond kListedFiles and folders without a track
};

// The cells of the live map at any depth. A cell is a folder (a track), a file or the rest of a
// folder; a split folder has cells as children, and the walk asks about its entries only.
// With a tree before (a shape), the cells are its blocks, split by size from the root; a folder
// takes the block whose salted path hash it has, when that block is a cell of its folder, and a
// folder the shape does not have gets no track. Without one, the root and the top folders are
// split, and a folder of depth 2 to kSplitDepth splits by its listing (a chain link or many
// folders) while tracks are left.
class LiveTracker : public Tracker {
 public:
  explicit LiveTracker(std::shared_ptr<const store::Shape> shape,
                       std::uint32_t max_tracks = kMaxTracks);

  TrackAnswer ask(std::size_t worker, std::uint32_t key, const os::Entry& entry,
                  std::uint32_t dir) override;
  void listed(std::size_t worker, std::uint32_t key) override;
  std::uint32_t split(std::size_t worker, std::uint32_t track, std::uint64_t files,
                      std::uint64_t dirs) override;

  // Null without a tree before.
  [[nodiscard]] const store::Shape* shape() const { return shape_.get(); }
  // With a shape: the cells of a split block, the largest first; empty for a block not split.
  [[nodiscard]] const std::vector<std::uint32_t>& cells_of(std::uint32_t block) const;
  [[nodiscard]] bool split_block(std::uint32_t block) const {
    return block < split_blocks_.size() && split_blocks_[block];
  }
  [[nodiscard]] std::size_t cells() const { return cells_; }
  // Tracks given out so far, the root included.
  [[nodiscard]] std::uint32_t used() const;
  // Read the next three only after a sample saw the track listed.
  [[nodiscard]] bool split_track(std::uint32_t track) const { return keys_[track] != kNoTrack; }
  [[nodiscard]] const Listing& listing(std::uint32_t track) const { return listings_[track]; }
  [[nodiscard]] std::uint32_t depth(std::uint32_t track) const { return depths_[track]; }
  // Only after ended(): the size of a file of the listing in the scan result, where one link of
  // a file with more links has its size.
  [[nodiscard]] std::uint64_t final_size(std::uint32_t track, std::size_t file) const;

 private:
  void prepare(std::size_t workers) override;
  void ending(const ScanResult& result) override;
  void choose_cells();
  [[nodiscard]] std::uint32_t match(std::uint32_t parent_block, const std::string& path) const;
  TrackAnswer track_dir(std::size_t worker, std::uint32_t key, std::string_view name);

  std::shared_ptr<const store::Shape> shape_;
  std::vector<std::vector<std::uint32_t>> cells_of_;  // by split block
  std::vector<bool> split_blocks_;
  std::size_t cells_ = 0;
  std::unordered_map<std::uint64_t, std::uint32_t> by_hash_;  // the cells of the shape
  std::atomic<std::uint32_t> next_{1};
  // By track; written by the worker that lists the folder above (keys_ and the listing: the
  // worker that lists the folder), before the folder's finish.
  std::vector<Listing> listings_;
  std::vector<std::string> paths_;  // of split folders, with a shape
  std::vector<std::uint32_t> blocks_;
  std::vector<std::uint32_t> keys_;
  std::vector<std::uint32_t> depths_;
  std::vector<std::string> scratch_;  // one path buffer per worker
  // By track, for a listing with a link: the sizes of its files in the result. Set at the end.
  std::unordered_map<std::uint32_t, std::vector<std::uint64_t>> final_sizes_;
};

}  // namespace maior::server
