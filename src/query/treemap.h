#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "query/age.h"
#include "query/groups.h"
#include "query/metric.h"
#include "tree/tree.h"
#include "treemap/rect.h"

namespace maior::query {

using ColorKey = std::function<int(const tree::Tree&, tree::NodeRef)>;
// Rects at least this big get a label.
struct LabelSize {
  double width = 0;
  double height = 0;
};

// The map of only the delete set. Folders that stay to hold kept items contribute only
// their removable branches, in the chosen metric.
class SetLayout {
 public:
  // Members none inside another, each with kept nodes strictly inside it, none inside another.
  SetLayout(const tree::Tree& tree, Metric metric, std::span<const tree::Cut> members);

  // The size of a node on this map; `in_member`: its folder is a member or inside one.
  [[nodiscard]] std::uint64_t size(tree::NodeRef node, bool in_member) const;
  // Whether the content of the node counts whole, as for size().
  [[nodiscard]] bool in_member(tree::NodeRef node, bool folder_in_member) const;
  // The same for any node, from the nodes above it.
  [[nodiscard]] bool in_member(tree::NodeRef node) const;
  // The size of any node on this map.
  [[nodiscard]] std::uint64_t value(tree::NodeRef node) const;
  // Hidden members are reported in allocated bytes regardless of the map metric.
  [[nodiscard]] std::uint64_t member_allocated(tree::NodeRef member) const;

 private:
  struct Entry {
    std::uint64_t size = 0;
    std::uint64_t allocated = 0;
    bool in_member = false;
  };

  const tree::Tree& tree_;
  Metric metric_;
  std::unordered_map<std::uint32_t, Entry> parts_;
};

struct TreemapRequest {
  double width = 0;
  double height = 0;
  double min_px = 2;
  std::size_t max_rects = 50000;
  Metric metric = Metric::allocated;
  ColorKey color_key = file_type_key;
  // A chain of directories, each with one child that is a directory, becomes one rect.
  bool collapse = false;
  std::optional<LabelSize> label_size;  // none: no labels
  // The scan finish time: rect ages are counted to it.
  UnixTime age_reference = 0;
  // Set: only the delete set is laid out, and `values` are of it.
  const SetLayout* set = nullptr;
};

enum class RectKind : std::uint8_t { file = 0, dir = 1, other = 2 };

struct MapRect {
  tree::NodeRef node;    // kNoNode for "other"; the top of a collapsed chain
  tree::NodeRef parent;  // kNoNode for the first rect
  std::uint32_t depth = 0;
  RectKind kind = RectKind::file;
  int color = kNoGroup;  // from TreemapRequest::color_key; kNoGroup for "other"
  // Of the node's modified; for "other", of the newest item it joins.
  int age = kUnknownAge;
  treemap::Rect box;
};

struct Chain {
  tree::NodeRef top;
  std::vector<tree::NodeRef> members;  // below the top, top to deepest
};

struct TreemapResult {
  std::vector<MapRect> rects;  // a parent always before its children
  // In rect order; the members of a chain follow its top.
  std::vector<tree::NodeRef> labels;
  std::vector<Chain> chains;
  bool truncated = false;
};

// The subtree of `node`, largest rect first. This walk decides what is shown (descend, join into
// "other", stop); the squarified layout gives the geometry and the color key the color. Children
// that cannot reach min_px on both sides join one "other" rect for each directory. At max_rects the
// smallest rects are cut, so the map stays evenly detailed.
[[nodiscard]] TreemapResult treemap(const tree::Tree& tree, tree::NodeRef node,
                                    const TreemapRequest& request);

}  // namespace maior::query
