#pragma once

// The product queries for any layout: copies of src/query with tree::Tree replaced by a layout.
// On the baseline each gives what the product function gives (layout_test checks it), so a
// candidate that gives the same answers answers as the product would.

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <numeric>
#include <optional>
#include <queue>
#include <string>
#include <string_view>
#include <vector>

#include "layout/layout.h"
#include "query/age.h"
#include "query/breakdown.h"
#include "query/groups.h"
#include "query/metric.h"
#include "query/node.h"
#include "query/search.h"
#include "query/treemap.h"
#include "rules/rule_set.h"
#include "treemap/squarified.h"

namespace maior::layout {

// As in query/groups.cpp.
inline bool has_extension(std::string_view file_name) {
  constexpr std::size_t kLongestExtension = 16;
  const std::size_t dot = file_name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return false;
  const std::size_t length = file_name.size() - dot - 1;
  return length != 0 && length <= kLongestExtension;
}

template <Layout L>
int file_type_key(const L& layout, NodeRef node, NameScratch& scratch,
                  NameScratch& parent_scratch) {
  if (is_dir(layout, node)) return query::kNoGroup;
  const std::string_view name = layout.name(node, scratch);
  if (has_extension(name)) return query::group_of(name);
  const NodeRef parent = layout.parent(node);
  return query::group_of(
      name, parent == tree::kNoNode ? std::string_view() : layout.name(parent, parent_scratch));
}

template <Layout L>
std::uint64_t metric_value(const L& layout, NodeRef node, query::Metric metric) {
  switch (metric) {
    case query::Metric::allocated:
      return layout.allocated(node);
    case query::Metric::logical:
      return layout.logical(node);
    case query::Metric::files:
      return layout.files(node);
  }
  return 0;
}

// query::treemap with the file type colour key; request.color_key is not used.
template <Layout L>
class MapMaker {
 public:
  MapMaker(const L& layout, const query::TreemapRequest& request)
      : layout_(layout), request_(request) {}

  query::TreemapResult run(NodeRef node) {
    using query::MapRect;
    using query::RectKind;
    if (!contains(layout_, node) || request_.max_rects == 0) return {};
    push(MapRect{.node = node,
                 .parent = tree::kNoNode,
                 .kind = is_dir(layout_, node) ? RectKind::dir : RectKind::file,
                 .box = treemap::Rect{0, 0, request_.width, request_.height}},
         request_.width * request_.height);
    while (!queue_.empty()) {
      if (result_.rects.size() == request_.max_rects) {
        result_.truncated = true;
        break;
      }
      MapRect rect = queue_.top().rect;
      queue_.pop();
      emit(rect);
    }
    return std::move(result_);
  }

 private:
  using MapRect = query::MapRect;
  using RectKind = query::RectKind;
  using Rect = treemap::Rect;

  struct Candidate {
    double area = 0;
    std::uint64_t order = 0;
    MapRect rect;

    bool operator<(const Candidate& other) const {
      if (area != other.area) return area < other.area;
      return order > other.order;
    }
  };

  [[nodiscard]] double size(NodeRef node) const {
    return static_cast<double>(metric_value(layout_, node, request_.metric));
  }

  void push(const MapRect& rect, double area) { queue_.push(Candidate{area, next_order_++, rect}); }

  void label(const MapRect& rect) {
    if (rect.kind == RectKind::other) return;
    const auto& size = request_.label_size;
    if (size && rect.box.w >= size->width && rect.box.h >= size->height) {
      result_.labels.push_back(rect.node);
    }
  }

  void emit(MapRect rect) {
    if (rect.kind != RectKind::other) {
      if (request_.color_key) rect.color = file_type_key(layout_, rect.node, scratch_, parent_);
      rect.age = query::age_class(layout_.modified(rect.node), request_.age_reference);
    }
    result_.rects.push_back(rect);
    label(rect);
    if (rect.kind != RectKind::dir) return;

    NodeRef content = rect.node;
    std::uint32_t depth = rect.depth;
    if (request_.collapse) {
      query::Chain chain{.top = rect.node};
      while (layout_.children(content).size() == 1 &&
             is_dir(layout_, *layout_.children(content).begin())) {
        content = *layout_.children(content).begin();
        chain.members.push_back(content);
        ++depth;
      }
      if (!chain.members.empty()) {
        if (request_.label_size) {
          result_.labels.insert(result_.labels.end(), chain.members.begin(), chain.members.end());
        }
        result_.chains.push_back(std::move(chain));
      }
    }
    expand(rect, content, depth + 1);
  }

  void collect_children(NodeRef dir) {
    nodes_.clear();
    for (const NodeRef child : layout_.children(dir)) {
      if (size(child) > 0) nodes_.push_back(child);
    }
    if (request_.metric != query::Metric::allocated) {
      std::ranges::stable_sort(nodes_, std::greater<>(), [this](NodeRef c) { return size(c); });
    }
    sizes_.resize(nodes_.size());
    std::ranges::transform(nodes_, sizes_.begin(), [this](NodeRef c) { return size(c); });
  }

  void place(std::size_t shown, const Rect& box) {
    blocks_.assign(sizes_.begin(), sizes_.begin() + static_cast<std::ptrdiff_t>(shown));
    if (shown < sizes_.size()) {
      blocks_.push_back(
          std::accumulate(sizes_.begin() + static_cast<std::ptrdiff_t>(shown), sizes_.end(), 0.0));
    }
    boxes_.resize(blocks_.size());
    treemap::squarify(blocks_, box, boxes_);
  }

  [[nodiscard]] bool big_enough(const Rect& box) const {
    return box.w >= request_.min_px && box.h >= request_.min_px;
  }

  void expand(const MapRect& dir, NodeRef content, std::uint32_t child_depth) {
    const Rect& box = dir.box;
    if (!big_enough(box) || box.w <= 0 || box.h <= 0) return;
    collect_children(content);
    if (sizes_.empty()) return;

    const double scale = box.w * box.h / std::accumulate(sizes_.begin(), sizes_.end(), 0.0);
    const double min_area = request_.min_px * request_.min_px;
    std::size_t shown = static_cast<std::size_t>(
        std::ranges::find_if(sizes_, [&](double s) { return s * scale < min_area; }) -
        sizes_.begin());
    while (true) {
      place(shown, box);
      const auto small =
          std::ranges::find_if(boxes_.begin(), boxes_.begin() + static_cast<std::ptrdiff_t>(shown),
                               [this](const Rect& placed) { return !big_enough(placed); });
      if (small == boxes_.begin() + static_cast<std::ptrdiff_t>(shown)) break;
      shown = static_cast<std::size_t>(small - boxes_.begin());
    }

    for (std::size_t i = 0; i < shown; ++i) {
      push(MapRect{.node = nodes_[i],
                   .parent = dir.node,
                   .depth = child_depth,
                   .kind = is_dir(layout_, nodes_[i]) ? RectKind::dir : RectKind::file,
                   .box = boxes_[i]},
           sizes_[i] * scale);
    }
    if (shown < sizes_.size()) {
      push(MapRect{.parent = dir.node,
                   .depth = child_depth,
                   .kind = RectKind::other,
                   .age = query::age_class(newest_from(shown), request_.age_reference),
                   .box = boxes_.back()},
           blocks_.back() * scale);
    }
  }

  [[nodiscard]] std::optional<UnixTime> newest_from(std::size_t first) const {
    const UnixTime limit = add_seconds(request_.age_reference, kFutureSlack);
    std::optional<UnixTime> newest;
    for (std::size_t i = first; i < nodes_.size(); ++i) {
      const auto time = layout_.modified(nodes_[i]);
      if (time && *time <= limit && (!newest || *time > *newest)) newest = time;
    }
    return newest;
  }

  const L& layout_;
  const query::TreemapRequest& request_;
  query::TreemapResult result_;
  std::priority_queue<Candidate> queue_;
  std::uint64_t next_order_ = 0;
  std::vector<NodeRef> nodes_;
  std::vector<double> sizes_;
  std::vector<double> blocks_;
  std::vector<Rect> boxes_;
  NameScratch scratch_;
  NameScratch parent_;
};

template <Layout L>
query::TreemapResult treemap(const L& layout, NodeRef node, const query::TreemapRequest& request) {
  return MapMaker<L>(layout, request).run(node);
}

template <Layout L>
std::optional<query::ChildrenPage> children_page(const L& layout, NodeRef node, std::size_t offset,
                                                 std::size_t limit,
                                                 query::Metric metric = query::Metric::allocated) {
  if (!contains(layout, node)) return std::nullopt;
  const ChildRange all = layout.children(node);
  query::ChildrenPage page{.total = all.size(), .offset = offset};
  if (metric == query::Metric::allocated) {
    const ChildRange slice = all.slice(offset, limit);
    page.items.assign(slice.begin(), slice.end());
    return page;
  }
  std::vector<NodeRef> sorted(all.begin(), all.end());
  std::ranges::stable_sort(sorted, std::greater<>(),
                           [&](NodeRef child) { return metric_value(layout, child, metric); });
  const std::size_t first = std::min(offset, sorted.size());
  const std::size_t last = first + std::min(limit, sorted.size() - first);
  page.items.assign(sorted.begin() + static_cast<std::ptrdiff_t>(first),
                    sorted.begin() + static_cast<std::ptrdiff_t>(last));
  return page;
}

template <Layout L>
std::optional<NodeRef> resolve(const L& layout, std::string_view path) {
  if (layout.size() == 0) return std::nullopt;
  NameScratch scratch;
  const std::string root(layout.name(tree::kRoot, scratch));
  const auto parts = query::parts_below(root, path);
  if (!parts) return std::nullopt;
  NodeRef current = tree::kRoot;
  for (const std::string_view part : *parts) {
    const ChildRange children = layout.children(current);
    const auto found = std::ranges::find(
        children, part, [&](NodeRef child) { return layout.name(child, scratch); });
    if (found == children.end()) return std::nullopt;
    current = *found;
  }
  return current;
}

namespace search_detail {

struct Key {
  query::MatchGroup group = query::MatchGroup::other;
  std::uint64_t allocated = 0;
  std::uint32_t id = 0;
};

inline bool better(const Key& a, const Key& b) {
  if (a.group != b.group) return a.group < b.group;
  if (a.allocated != b.allocated) return a.allocated > b.allocated;
  return a.id < b.id;
}

class TopKeys {
 public:
  explicit TopKeys(std::size_t limit) : limit_(limit) { keys_.reserve(limit); }

  void offer(const Key& key) {
    if (keys_.size() < limit_) {
      keys_.push_back(key);
      std::ranges::push_heap(keys_, better);
    } else if (limit_ > 0 && better(key, keys_.front())) {
      std::ranges::pop_heap(keys_, better);
      keys_.back() = key;
      std::ranges::push_heap(keys_, better);
    }
  }

  [[nodiscard]] query::SearchResult result(std::uint64_t total) {
    std::ranges::sort(keys_, better);
    query::SearchResult result{.total = total};
    for (const Key& key : keys_) result.items.emplace_back(key.id);
    return result;
  }

 private:
  std::size_t limit_;
  std::vector<Key> keys_;
};

// What a name gives for a query: no match, or the group of the match.
constexpr std::int8_t kUnknown = -2;
constexpr std::int8_t kNoMatch = -1;

inline std::int8_t judge(const query::SearchQuery& query, std::string_view name,
                         std::string& scratch) {
  if (!query.matches(name, scratch)) return kNoMatch;
  return static_cast<std::int8_t>(query::match_group(query, name, scratch));
}

}  // namespace search_detail

// query::search on one thread. A layout with a name dictionary judges each distinct name once.
template <Layout L>
query::SearchResult search(const L& layout, const query::SearchQuery& query, std::size_t limit = 50,
                           NodeRef under = tree::kRoot) {
  using namespace search_detail;
  if (!contains(layout, under) || query.words().empty()) return {};
  TopKeys top(limit);
  std::uint64_t total = 0;
  std::string folded;
  std::vector<std::int8_t> verdicts;
  if constexpr (NameDictionary<L>) {
    verdicts.assign(layout.name_count(), kUnknown);
    layout.for_each_name([&](std::uint32_t id, std::string_view name) {
      verdicts[id] = judge(query, name, folded);
    });
  }
  NameScratch scratch;
  for (ChildRange level = layout.children(under); !level.empty();
       level = layout.next_level(level)) {
    for (const NodeRef node : level) {
      std::int8_t verdict = 0;
      if constexpr (NameDictionary<L>) {
        verdict = verdicts[layout.name_id(node)];
      } else {
        verdict = judge(query, layout.name(node, scratch), folded);
      }
      if (verdict == kNoMatch) continue;
      ++total;
      top.offer({static_cast<query::MatchGroup>(verdict), layout.allocated(node), node.value()});
    }
  }
  return top.result(total);
}

template <Layout L>
std::vector<std::int8_t> file_groups(const L& layout) {
  std::vector<std::int8_t> groups(layout.size(), static_cast<std::int8_t>(query::kNoGroup));
  NameScratch scratch;
  NameScratch dir_scratch;
  for (std::uint32_t index = 0; index < layout.size(); ++index) {
    const NodeRef dir(index);
    if (!is_dir(layout, dir)) continue;
    const ChildRange children = layout.children(dir);
    if (children.empty()) continue;
    const std::string_view dir_name = layout.name(dir, dir_scratch);
    for (const NodeRef child : children) {
      if (is_dir(layout, child)) continue;
      groups[child.value()] =
          static_cast<std::int8_t>(query::group_of(layout.name(child, scratch), dir_name));
    }
  }
  if (layout.size() > 0 && !is_dir(layout, tree::kRoot)) {
    groups[0] = static_cast<std::int8_t>(query::group_of(layout.name(tree::kRoot, scratch)));
  }
  return groups;
}

// Keep the two original walks independent to check the combined product query and
// compare the cost of type and age lookups across layouts.
template <Layout L>
auto breakdown(const L& layout, NodeRef node, std::span<const std::int8_t> groups) {
  std::array<query::GroupTotals, query::kGroupCount> sums{};
  if (!contains(layout, node)) return sums;
  for (ChildRange level(node.value(), node.value() + 1); !level.empty();
       level = layout.next_level(level)) {
    for (const NodeRef n : level) {
      const int group = groups[n.value()];
      if (group == query::kNoGroup) continue;
      query::GroupTotals& totals = sums[static_cast<std::size_t>(group)];
      totals.allocated += layout.allocated(n);
      totals.logical += layout.logical(n);
      ++totals.files;
    }
  }
  return sums;
}

template <Layout L>
auto age_breakdown(const L& layout, NodeRef node, UnixTime reference) {
  std::array<query::GroupTotals, query::kAgeClassCount + 1> sums{};
  if (!contains(layout, node)) return sums;
  struct Children {
    ChildRange nodes;
    std::size_t slot = 0;
  };
  const query::AgeScale scale(reference);
  std::vector<Children> level;
  std::vector<Children> next;
  const auto add = [&](NodeRef n) {
    const std::size_t slot = scale.slot(layout.modified(n));
    query::GroupTotals& totals = sums[slot];
    totals.allocated += layout.allocated(n);
    totals.logical += layout.logical(n);
    if (!is_dir(layout, n)) {
      ++totals.files;
    } else if (!layout.children(n).empty()) {
      next.push_back({.nodes = layout.children(n), .slot = slot});
    }
  };
  add(node);
  while (!next.empty()) {
    level.swap(next);
    next.clear();
    for (const Children& children : level) {
      std::uint64_t allocated = 0;
      std::uint64_t logical = 0;
      for (const NodeRef child : children.nodes) {
        allocated += layout.allocated(child);
        logical += layout.logical(child);
        add(child);
      }
      sums[children.slot].allocated -= allocated;
      sums[children.slot].logical -= logical;
    }
  }
  return sums;
}

// Reads for the benchmark; each returns a number that must be the same for every layout.

// Depth first with a stack, as the rules walk goes: kind, allocated and modified of each node.
template <Layout L>
std::uint64_t walk_depth_first(const L& layout) {
  if (layout.size() == 0) return 0;
  std::uint64_t sum = 0;
  std::vector<NodeRef> stack{tree::kRoot};
  while (!stack.empty()) {
    const NodeRef node = stack.back();
    stack.pop_back();
    sum += layout.allocated(node) + layout.modified(node).value_or(0);
    if (!is_dir(layout, node)) continue;
    for (const NodeRef child : layout.children(node)) stack.push_back(child);
  }
  return sum;
}

// Level by level, as the breakdowns go: logical size and files of the files of a subtree.
template <Layout L>
std::uint64_t subtree_sum(const L& layout, NodeRef node) {
  std::uint64_t sum = 0;
  for (ChildRange level(node.value(), node.value() + 1); !level.empty();
       level = layout.next_level(level)) {
    for (const NodeRef n : level) {
      if (!is_dir(layout, n)) sum += layout.logical(n) + layout.files(n);
    }
  }
  return sum;
}

// What the children list of the page reads: name, kind and sizes of each child.
template <Layout L>
std::uint64_t list_children(const L& layout, std::span<const NodeRef> dirs) {
  std::uint64_t sum = 0;
  NameScratch scratch;
  for (const NodeRef dir : dirs) {
    for (const NodeRef child : layout.children(dir)) {
      sum += layout.name(child, scratch).size() + layout.allocated(child) + layout.logical(child) +
             layout.files(child) + static_cast<std::uint64_t>(layout.kind(child));
    }
  }
  return sum;
}

template <Layout L>
std::uint64_t path_lengths(const L& layout, std::span<const NodeRef> nodes) {
  std::uint64_t sum = 0;
  for (const NodeRef node : nodes) sum += path(layout, node).size();
  return sum;
}

// The part of the rules match that reads the tree: a depth-first walk that looks up the name of
// every child in the rule names (rules/matcher.cpp, Walk::visit).
template <Layout L>
std::uint64_t rule_name_pass(const L& layout, const rules::RuleSet& rules) {
  if (layout.size() == 0) return 0;
  std::uint64_t found = 0;
  NameScratch scratch;
  std::vector<NodeRef> stack{tree::kRoot};
  while (!stack.empty()) {
    const NodeRef node = stack.back();
    stack.pop_back();
    for (const NodeRef child : layout.children(node)) {
      if (rules.lookup(layout.name(child, scratch)) != nullptr) ++found;
      if (is_dir(layout, child)) stack.push_back(child);
    }
  }
  return found;
}

}  // namespace maior::layout
