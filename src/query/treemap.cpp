#include "query/treemap.h"

#include <algorithm>
#include <numeric>
#include <queue>
#include <utility>

#include "treemap/squarified.h"

namespace maior::query {
namespace {

using tree::NodeRef;
using tree::Tree;
using treemap::Rect;

// A rect that is laid out but not yet in the result. The walk takes the largest first; a child
// is never larger than its parent, so the result holds every rect above some size.
struct Candidate {
  double area = 0;
  std::uint64_t order = 0;  // ties: the one laid out first
  bool in_member = false;   // with a set map: the content of the rect counts whole
  MapRect rect;

  bool operator<(const Candidate& other) const {
    if (area != other.area) return area < other.area;
    return order > other.order;
  }
};

class MapMaker {
 public:
  MapMaker(const Tree& tree, const TreemapRequest& request) : tree_(tree), request_(request) {}

  TreemapResult run(NodeRef node) {
    if (!tree_.contains(node) || request_.max_rects == 0) return {};
    in_member_ = request_.set != nullptr && request_.set->in_member(node);
    push(MapRect{.node = node,
                 .parent = tree::kNoNode,
                 .kind = tree_.is_dir(node) ? RectKind::dir : RectKind::file,
                 .box = Rect{0, 0, request_.width, request_.height}},
         request_.width * request_.height);
    while (!queue_.empty()) {
      if (result_.rects.size() == request_.max_rects) {
        result_.truncated = true;
        break;
      }
      const Candidate next = queue_.top();
      queue_.pop();
      in_member_ = next.in_member;
      emit(next.rect);
    }
    return std::move(result_);
  }

 private:
  // With a set map: as the set has it, inside the folder that in_member_ describes.
  [[nodiscard]] double size(NodeRef node) const {
    if (request_.set != nullptr) return static_cast<double>(request_.set->size(node, in_member_));
    return static_cast<double>(metric_value(tree_, node, request_.metric));
  }

  // The area from the size, not from the box: equal sizes tie exactly and keep the tree order.
  void push(const MapRect& rect, double area) {
    const bool in_member =
        request_.set != nullptr && request_.set->in_member(rect.node, in_member_);
    queue_.push(Candidate{area, next_order_++, in_member, rect});
  }

  void label(const MapRect& rect) {
    if (rect.kind == RectKind::other) return;
    const auto& size = request_.label_size;
    if (size && rect.box.w >= size->width && rect.box.h >= size->height) {
      result_.labels.push_back(rect.node);
    }
  }

  void emit(MapRect rect) {
    if (rect.kind != RectKind::other) {
      if (request_.color_key) rect.color = request_.color_key(tree_, rect.node);
      rect.age = age_class(tree_.modified(rect.node), request_.age_reference);
    }
    result_.rects.push_back(rect);
    label(rect);
    if (rect.kind != RectKind::dir) return;

    NodeRef content = rect.node;
    std::uint32_t depth = rect.depth;
    if (request_.collapse) {
      Chain chain{.top = rect.node};
      while (tree_.child_count(content) == 1 && tree_.is_dir(*tree_.children(content).begin()) &&
             (request_.set == nullptr || size(*tree_.children(content).begin()) > 0)) {
        content = *tree_.children(content).begin();
        if (request_.set != nullptr) in_member_ = request_.set->in_member(content, in_member_);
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

  // Children with a size, largest first under the request's metric.
  void collect_children(NodeRef dir) {
    if (request_.set != nullptr) {
      collect_set_children(dir);
      return;
    }
    nodes_.clear();
    for (const NodeRef child : tree_.children(dir)) {
      if (size(child) > 0) nodes_.push_back(child);
    }
    if (request_.metric != Metric::allocated) {
      std::ranges::stable_sort(nodes_, std::greater<>(), [this](NodeRef c) { return size(c); });
    }
    sizes_.resize(nodes_.size());
    std::ranges::transform(nodes_, sizes_.begin(), [this](NodeRef c) { return size(c); });
  }

  // The same with the sizes of the set: one lookup per child, a sort only when the order changed.
  void collect_set_children(NodeRef dir) {
    nodes_.clear();
    sizes_.clear();
    bool sorted = true;
    for (const NodeRef child : tree_.children(dir)) {
      const double part = size(child);
      if (part <= 0) continue;
      sorted = sorted && (sizes_.empty() || part <= sizes_.back());
      nodes_.push_back(child);
      sizes_.push_back(part);
    }
    if (sorted) return;
    order_.resize(nodes_.size());
    std::iota(order_.begin(), order_.end(), std::size_t{0});
    std::ranges::stable_sort(order_, std::greater<>(), [this](std::size_t i) { return sizes_[i]; });
    unsorted_nodes_.assign(nodes_.begin(), nodes_.end());
    unsorted_sizes_.assign(sizes_.begin(), sizes_.end());
    for (std::size_t i = 0; i < order_.size(); ++i) {
      nodes_[i] = unsorted_nodes_[order_[i]];
      sizes_[i] = unsorted_sizes_[order_[i]];
    }
  }

  // Lays out the first `shown` children plus one block for the rest, into boxes_.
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

  // The children of `content` (dir itself, or the deepest member of its chain) go into dir's box.
  void expand(const MapRect& dir, NodeRef content, std::uint32_t child_depth) {
    const Rect& box = dir.box;
    if (!big_enough(box) || box.w <= 0 || box.h <= 0) return;
    collect_children(content);
    if (sizes_.empty()) return;

    // A block below min_px squared in area can't be min_px on both sides; skip its layout work.
    const double scale = box.w * box.h / std::accumulate(sizes_.begin(), sizes_.end(), 0.0);
    const double min_area = request_.min_px * request_.min_px;
    std::size_t shown = static_cast<std::size_t>(
        std::ranges::find_if(sizes_, [&](double s) { return s * scale < min_area; }) -
        sizes_.begin());
    // Squarified rows depend on their neighbours, so a cut can make a kept block too small;
    // repeat with fewer until all kept blocks are big enough.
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
                   .kind = tree_.is_dir(nodes_[i]) ? RectKind::dir : RectKind::file,
                   .box = boxes_[i]},
           sizes_[i] * scale);
    }
    if (shown < sizes_.size()) {
      push(MapRect{.parent = dir.node,
                   .depth = child_depth,
                   .kind = RectKind::other,
                   .age = age_class(newest_from(shown), request_.age_reference),
                   .box = boxes_.back()},
           blocks_.back() * scale);
    }
  }

  // Among nodes_ from `first` on; a file time too far after the scan is not believed.
  [[nodiscard]] std::optional<UnixTime> newest_from(std::size_t first) const {
    const UnixTime limit = add_seconds(request_.age_reference, kFutureSlack);
    std::optional<UnixTime> newest;
    for (std::size_t i = first; i < nodes_.size(); ++i) {
      const auto time = tree_.modified(nodes_[i]);
      if (time && *time <= limit && (!newest || *time > *newest)) newest = time;
    }
    return newest;
  }

  const Tree& tree_;
  const TreemapRequest& request_;
  bool in_member_ = false;  // of the rect that is laid out, and so of the sizes of its children
  TreemapResult result_;
  std::priority_queue<Candidate> queue_;
  std::uint64_t next_order_ = 0;
  std::vector<NodeRef> nodes_;
  std::vector<std::size_t> order_;
  std::vector<NodeRef> unsorted_nodes_;
  std::vector<double> unsorted_sizes_;
  std::vector<double> sizes_;
  std::vector<double> blocks_;
  std::vector<Rect> boxes_;
};

}  // namespace

SetLayout::SetLayout(const Tree& tree, Metric metric, std::span<const tree::Cut> members)
    : tree_(tree), metric_(metric) {
  const auto value = [&](NodeRef node) { return metric_value(tree, node, metric); };
  for (const tree::Cut& member : members) {
    std::uint64_t kept_total = 0;
    for (const NodeRef kept : member.kept) {
      const std::uint64_t kept_size = value(kept);
      kept_total += kept_size;
      parts_[kept.value()] = Entry{.part = Part::kept};
      for (NodeRef up = tree.parent(kept); up != member.node && up != tree::kNoNode;
           up = tree.parent(up)) {
        auto [entry, added] = parts_.try_emplace(up.value(), Entry{.size = value(up)});
        entry->second.part = Part::kept_way;
        entry->second.size -= std::min(entry->second.size, kept_size);
      }
    }
    const std::uint64_t own = value(member.node) - std::min(value(member.node), kept_total);
    parts_[member.node.value()] = Entry{.size = own, .part = Part::member};
    for (NodeRef up = tree.parent(member.node); up != tree::kNoNode; up = tree.parent(up)) {
      parts_[up.value()].size += own;
    }
  }
}

std::uint64_t SetLayout::size(NodeRef node, bool in_member) const {
  const auto found = parts_.find(node.value());
  if (found != parts_.end()) return found->second.size;
  return in_member ? metric_value(tree_, node, metric_) : 0;
}

bool SetLayout::in_member(NodeRef node, bool folder_in_member) const {
  const auto found = parts_.find(node.value());
  if (found == parts_.end()) return folder_in_member;
  return found->second.part == Part::member || found->second.part == Part::kept_way;
}

bool SetLayout::in_member(NodeRef node) const {
  for (NodeRef up = node; up != tree::kNoNode; up = tree_.parent(up)) {
    const auto found = parts_.find(up.value());
    if (found == parts_.end()) continue;
    // Beside the way or below a kept item nothing is in the set.
    return found->second.part == Part::member || found->second.part == Part::kept_way;
  }
  return false;
}

std::uint64_t SetLayout::value(NodeRef node) const { return size(node, in_member(node)); }

TreemapResult treemap(const Tree& tree, NodeRef node, const TreemapRequest& request) {
  return MapMaker(tree, request).run(node);
}

}  // namespace maior::query
