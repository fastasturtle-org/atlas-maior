#include "layout/candidates.h"

#include <algorithm>
#include <stdexcept>

namespace maior::layout {

HotCold::HotCold(const tree::Tree& tree) : names_(tree) {
  const std::size_t n = tree.size();
  hot_.reserve(n);
  logical_.reserve(n);
  files_.reserve(n);
  dirs_.reserve(n);
  created_.reserve(n);
  modified_.reserve(n);
  for (std::uint32_t i = 0; i < n; ++i) {
    const NodeRef node(i);
    const ChildRange children = tree.children(node);
    if (children.size() >= kDirBit) throw std::length_error("too many children");
    hot_.push_back(Hot{.allocated = tree.allocated(node),
                       .first_child = (*children.begin()).value(),
                       .count_and_kind = static_cast<std::uint32_t>(children.size()) |
                                         (tree.is_dir(node) ? kDirBit : 0)});
    logical_.push_back(tree.logical(node));
    files_.push_back(static_cast<std::uint32_t>(tree.files(node)));
    dirs_.push_back(static_cast<std::uint32_t>(tree.dirs(node)));
    created_.push_back(tree.created(node).value_or(kNoTime));
    modified_.push_back(tree.modified(node).value_or(kNoTime));
  }
}

NodeRef HotCold::parent(NodeRef node) const {
  if (node == tree::kRoot || node.value() >= size()) return tree::kNoNode;
  const auto before = hot_.begin() + node.value();
  const auto after =
      std::upper_bound(hot_.begin(), before, node.value(),
                       [](std::uint32_t value, const Hot& hot) { return value < hot.first_child; });
  return NodeRef(static_cast<std::uint32_t>(after - hot_.begin()) - 1);
}

FieldBytes HotCold::bytes() const {
  const std::size_t hot = hot_.capacity();
  FieldBytes bytes{.structure = hot * 8,
                   .allocated = hot * 8,
                   .logical = capacity_bytes(logical_),
                   .counts = capacity_bytes(files_) + capacity_bytes(dirs_),
                   .times = capacity_bytes(created_) + capacity_bytes(modified_)};
  names_.add_bytes(bytes);
  return bytes;
}

}  // namespace maior::layout
