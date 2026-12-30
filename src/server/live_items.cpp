#include "server/live_items.h"

#include <algorithm>
#include <optional>

#include "query/groups.h"

namespace maior::server {

LiveItems::LiveItems(std::shared_ptr<const LiveTracker> tracker) : tracker_(std::move(tracker)) {}

TrackSample LiveItems::sample(std::uint32_t track) const {
  return track < samples_.size() ? samples_[track] : tracker_->sample(track);
}

std::int64_t LiveItems::id_of(std::int64_t folder, std::uint32_t block, std::string_view name) {
  if (block != kNoBlock) return block;
  std::string key = std::to_string(folder);
  key.push_back('/');
  key.append(name);
  const auto [at, added] = new_ids_.try_emplace(std::move(key), next_id_);
  if (added) ++next_id_;
  return at->second;
}

std::size_t LiveItems::add(api::LiveItem item) {
  nodes_.push_back({.item = std::move(item)});
  return nodes_.size() - 1;
}

std::uint64_t LiveItems::count_of(std::string_view top, std::string_view child) const {
  if (!counts_) return 0;
  if (child.empty()) {
    const auto found = counts_->top.find(std::string(top));
    return found != counts_->top.end() ? found->second : 0;
  }
  const auto folder = counts_->children.find(std::string(top));
  if (folder == counts_->children.end()) return 0;
  const auto found = folder->second.find(std::string(child));
  return found != folder->second.end() ? found->second : 0;
}

// What a split block of the shape holds beside its cells.
std::uint64_t LiveItems::old_rest(std::uint32_t block) const {
  if (block == kNoBlock || !tracker_->split_block(block)) return 0;
  const auto& blocks = tracker_->shape()->blocks;
  std::uint64_t cells = 0;
  for (const std::uint32_t kid : tracker_->cells_of(block)) cells += blocks[kid].size;
  return blocks[block].size > cells ? blocks[block].size - cells : 0;
}

// A folder with a track, and the cells below it. `top`: the name of its top folder.
std::size_t LiveItems::track_cell(const ListedEntry& entry, std::int64_t parent,
                                  std::string_view top) {
  const std::uint32_t track = entry.track;
  const std::uint32_t depth = tracker_->depth(track);
  api::LiveItem item{.id = id_of(parent, entry.block, entry.name), .parent = parent, .kind = 1};
  if (depth == 1) item.name = entry.name;
  tracks_[item.id] = track;
  const std::size_t node = add(std::move(item));
  const TrackSample own = sample(track);
  if (own.listed && tracker_->split_track(track)) {
    listed_kids(node, track, entry.block, depth == 1 ? std::string_view(entry.name) : top,
                entry.name);
  } else if (!own.listed && tracker_->split_block(entry.block)) {
    shape_kids(node, entry.block);
  }
  api::LiveItem& cell = nodes_[node].item;
  cell.count = depth == 1 ? count_of(entry.name, {}) : depth == 2 ? count_of(top, entry.name) : 0;
  if (cell.count == 0 && own.listed) cell.count = tracker_->entries_of(track);
  if (ended_ && track < totals_.size()) {
    cell.size = cell.counted = totals_[track];
    cell.state = 2;
    return node;
  }
  // The bytes below: its own track and the folder cells below it, which were filled in first.
  std::uint64_t counted = own.bytes;
  bool done = own.done();
  for (const std::size_t kid : nodes_[node].kids) {
    const api::LiveItem& below = nodes_[kid].item;
    if (below.kind != 1 || own.listed == false) continue;
    counted += below.counted;
    done = done && below.state == 2;
  }
  const std::uint64_t old =
      entry.block != kNoBlock ? tracker_->shape()->blocks[entry.block].size : 0;
  cell.counted = counted;
  cell.state = done ? 2 : own.listed ? 1 : 0;
  cell.size = done ? counted : std::max(old, counted);
  return node;
}

// The cells of a split folder that the walk has listed: its folders, its largest files (with a
// shape those that are cells; without, only in the root), and the rest of it.
void LiveItems::listed_kids(std::size_t node, std::uint32_t track, std::uint32_t block,
                            std::string_view top, std::string_view folder) {
  const std::int64_t id = nodes_[node].item.id;
  const Listing& listing = tracker_->listing(track);
  for (const ListedEntry& entry : listing.dirs) {
    const std::size_t kid = track_cell(entry, id, top);
    nodes_[node].kids.push_back(kid);
  }
  const bool shaped = tracker_->shape() != nullptr;
  std::uint64_t shown = 0;
  for (std::size_t i = 0; i < listing.files.size(); ++i) {
    const ListedEntry& entry = listing.files[i];
    if (shaped ? entry.block == kNoBlock : track != 0) continue;
    const std::uint64_t size = ended_ ? tracker_->final_size(track, i) : entry.size;
    api::LiveItem file{.id = id_of(id, entry.block, entry.name),
                       .parent = id,
                       .kind = 0,
                       .size = size,
                       .counted = size,
                       .state = 2,
                       .group = query::group_of(entry.name, folder)};
    if (track == 0) file.name = entry.name;
    shown += size;
    const std::size_t kid = add(std::move(file));
    nodes_[node].kids.push_back(kid);
  }
  // Its own files and the folders without a track.
  api::LiveItem rest{.id = rest_id(id), .parent = id, .kind = 2};
  const TrackSample own = sample(track);
  if (ended_ && track < totals_.size()) {
    std::uint64_t cells = shown;
    for (const std::size_t kid : nodes_[node].kids) {
      if (nodes_[kid].item.kind == 1) cells += nodes_[kid].item.size;
    }
    rest.counted = rest.size = totals_[track] > cells ? totals_[track] - cells : 0;
    rest.state = 2;
  } else {
    rest.counted = own.bytes > shown ? own.bytes - shown : 0;
    rest.state = own.done() ? 2 : 1;
    rest.size = own.done() ? rest.counted : std::max(old_rest(block), rest.counted);
  }
  const std::uint64_t entries = tracker_->entries_of(track);
  rest.count = entries > listing.dirs.size() ? entries - listing.dirs.size() : 0;
  // A first run carves a folder once by counts: its rest is there from the start.
  if (rest.size > 0 || !shaped) {
    const std::size_t kid = add(std::move(rest));
    nodes_[node].kids.push_back(kid);
  }
}

// The cells of a split block of the shape that the walk has not listed: old sizes, not reached.
void LiveItems::shape_kids(std::size_t node, std::uint32_t block) {
  const std::int64_t id = nodes_[node].item.id;
  const auto& blocks = tracker_->shape()->blocks;
  for (const std::uint32_t kid : tracker_->cells_of(block)) {
    api::LiveItem cell{.id = kid,
                       .parent = id,
                       .kind = static_cast<std::uint8_t>(blocks[kid].dir ? 1 : 0),
                       .size = blocks[kid].size};
    const std::size_t at = add(std::move(cell));
    nodes_[node].kids.push_back(at);
    if (tracker_->split_block(kid)) shape_kids(at, kid);
  }
  const std::uint64_t rest = old_rest(block);
  if (rest > 0) {
    const std::size_t at = add({.id = rest_id(id), .parent = id, .kind = 2, .size = rest});
    nodes_[node].kids.push_back(at);
  }
}

// The largest cells of a folder, then the rest of it in one cell; a cell folded into the rest
// leaves the answer with the cells below it.
void LiveItems::cap(std::size_t node, std::size_t max) {
  const std::int64_t rest_of = rest_id(nodes_[node].item.id);
  if (nodes_[node].kids.size() > max) {
    nodes_.reserve(nodes_.size() + 1);  // the rest below may be new: keep `kids` valid
  }
  std::vector<std::size_t>& kids = nodes_[node].kids;
  std::optional<std::size_t> rest;
  const auto listed_rest =
      std::ranges::find_if(kids, [&](std::size_t kid) { return nodes_[kid].item.id == rest_of; });
  if (listed_rest != kids.end()) {
    rest = *listed_rest;
    kids.erase(listed_rest);
  }
  std::ranges::sort(kids, [&](std::size_t a, std::size_t b) {
    const api::LiveItem& x = nodes_[a].item;
    const api::LiveItem& y = nodes_[b].item;
    return x.size != y.size ? x.size > y.size : x.id < y.id;
  });
  const std::size_t room = rest ? max - 1 : max;
  if (kids.size() > room) {
    if (!rest) rest = add({.id = rest_of, .parent = nodes_[node].item.id, .kind = 2, .state = 2});
    for (std::size_t i = max - 1; i < kids.size(); ++i) {
      const api::LiveItem folded = nodes_[kids[i]].item;
      api::LiveItem& sum = nodes_[*rest].item;
      sum.size += folded.size;
      sum.counted += folded.counted;
      sum.count += folded.count;
      if (folded.state != 2) sum.state = 1;
    }
    kids.resize(max - 1);
  }
  if (rest) kids.push_back(*rest);
}

void LiveItems::flatten(std::size_t node, std::vector<api::LiveItem>& out) {
  cap(node, node == 0 ? kTopItems : kChildItems);
  for (const std::size_t kid : nodes_[node].kids) {
    out.push_back(nodes_[kid].item);
    flatten(kid, out);
  }
}

api::ScanMap LiveItems::build() {
  // Before the counters: once the end is seen, all that the walk wrote is seen.
  ended_ = tracker_->ended();
  samples_.resize(tracker_->used());
  const bool begun = tracker_->sample(samples_);
  totals_ = tracker_->totals();
  tracks_.clear();
  nodes_.clear();
  add({.id = 0});
  rooted_ = begun && samples_.front().listed;
  if (rooted_) {
    listed_kids(0, 0, tracker_->shape() != nullptr ? 0 : kNoBlock, {}, {});
  } else if (tracker_->shape() != nullptr) {
    shape_kids(0, 0);
  } else if (counts_) {
    for (const std::string& name : counts_->names) {
      const std::size_t kid = add(
          {.id = id_of(0, kNoBlock, name), .parent = 0, .count = count_of(name, {}), .name = name});
      nodes_[0].kids.push_back(kid);
    }
  }
  api::ScanMap map{.final = ended_, .before = tracker_->shape() != nullptr};
  map.cells.reserve(nodes_.size());
  flatten(0, map.cells);
  return map;
}

std::uint32_t LiveItems::track_of(std::int64_t id) const {
  const auto found = tracks_.find(id);
  return found != tracks_.end() ? found->second : kNoTrack;
}

}  // namespace maior::server
