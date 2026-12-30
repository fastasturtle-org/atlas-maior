#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "api/backend.h"
#include "server/live_tracker.h"
#include "server/quick_pass.h"

namespace maior::server {

inline constexpr std::size_t kTopItems = 40;
inline constexpr std::size_t kChildItems = 200;
// The first id of an item that the tree before does not have.
inline constexpr std::int64_t kNewId = std::int64_t{1} << 26;

[[nodiscard]] constexpr std::int64_t rest_id(std::int64_t folder) { return -2 - folder; }

// The cells of the live map from one sample of the counters of the walk, a parent before its
// children. A cell keeps its id for the scan: the index of its block in the tree before, or a new
// id by its folder and name. Not thread safe.
class LiveItems {
 public:
  explicit LiveItems(std::shared_ptr<const LiveTracker> tracker);

  void set_counts(std::shared_ptr<const QuickCounts> counts) { counts_ = std::move(counts); }
  // Reads the counters. The answer has no revision and no total.
  [[nodiscard]] api::ScanMap build();
  // The last answer has the root listing of the walk.
  [[nodiscard]] bool rooted() const { return rooted_; }
  // The track of a folder cell of the last answer; kNoTrack for other ids.
  [[nodiscard]] std::uint32_t track_of(std::int64_t id) const;

 private:
  struct Node {
    api::LiveItem item;
    std::vector<std::size_t> kids;
  };

  [[nodiscard]] TrackSample sample(std::uint32_t track) const;
  [[nodiscard]] std::int64_t id_of(std::int64_t folder, std::uint32_t block, std::string_view name);
  std::size_t add(api::LiveItem item);
  std::size_t track_cell(const ListedEntry& entry, std::int64_t parent, std::string_view top);
  void listed_kids(std::size_t node, std::uint32_t track, std::uint32_t block, std::string_view top,
                   std::string_view folder);
  void shape_kids(std::size_t node, std::uint32_t block);
  void cap(std::size_t node, std::size_t max);
  void flatten(std::size_t node, std::vector<api::LiveItem>& out);
  [[nodiscard]] std::uint64_t count_of(std::string_view top, std::string_view child) const;
  [[nodiscard]] std::uint64_t old_rest(std::uint32_t block) const;

  std::shared_ptr<const LiveTracker> tracker_;
  std::shared_ptr<const QuickCounts> counts_;
  std::vector<TrackSample> samples_;
  std::span<const std::uint64_t> totals_;
  bool ended_ = false;
  bool rooted_ = false;
  std::vector<Node> nodes_;
  std::unordered_map<std::string, std::int64_t> new_ids_;
  std::int64_t next_id_ = kNewId;
  std::unordered_map<std::int64_t, std::uint32_t> tracks_;
};

}  // namespace maior::server
