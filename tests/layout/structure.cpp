#include "layout/structure.h"

#include <algorithm>
#include <stdexcept>

namespace maior::layout {
namespace {

// Files of a product tree count 1 and no directories; a layout that does not keep them for
// files would change them silently.
void check_file_counts(const tree::Tree& tree, NodeRef node) {
  if (tree.files(node) != 1 || tree.dirs(node) != 0 || tree.child_count(node) != 0) {
    throw std::invalid_argument("a file node must count 1 file, 0 directories, no children");
  }
}

}  // namespace

PlainStructure::PlainStructure(const tree::Tree& tree) {
  const std::size_t n = tree.size();
  first_child_.reserve(n);
  child_count_.reserve(n);
  kind_.reserve(n);
  files_.reserve(n);
  dirs_.reserve(n);
  for (std::uint32_t i = 0; i < n; ++i) {
    const NodeRef node(i);
    const ChildRange children = tree.children(node);
    first_child_.push_back((*children.begin()).value());
    child_count_.push_back(static_cast<std::uint32_t>(children.size()));
    kind_.push_back(static_cast<std::uint8_t>(tree.kind(node)));
    files_.push_back(static_cast<std::uint32_t>(tree.files(node)));
    dirs_.push_back(static_cast<std::uint32_t>(tree.dirs(node)));
  }
}

// As tree::Tree::parent: the last node whose first child is not above this one.
NodeRef PlainStructure::parent(NodeRef node) const {
  if (node == tree::kRoot || node.value() >= size()) return tree::kNoNode;
  const auto before = first_child_.begin() + node.value();
  const auto after = std::upper_bound(first_child_.begin(), before, node.value());
  return NodeRef(static_cast<std::uint32_t>(after - first_child_.begin()) - 1);
}

void PlainStructure::add_bytes(FieldBytes& bytes) const {
  bytes.structure +=
      capacity_bytes(first_child_) + capacity_bytes(child_count_) + capacity_bytes(kind_);
  bytes.counts += capacity_bytes(files_) + capacity_bytes(dirs_);
}

DirStructure::DirStructure(const tree::Tree& tree) {
  const std::size_t n = tree.size();
  std::vector<bool> is_dir(n);
  for (std::uint32_t i = 0; i < n; ++i) {
    const NodeRef node(i);
    if (!tree.is_dir(node)) {
      check_file_counts(tree, node);
      continue;
    }
    is_dir[i] = true;
    first_child_.push_back((*tree.children(node).begin()).value());
    files_.push_back(static_cast<std::uint32_t>(tree.files(node)));
    dirs_.push_back(static_cast<std::uint32_t>(tree.dirs(node)));
  }
  first_child_.push_back(static_cast<std::uint32_t>(n));
  is_dir_ = BitRank(is_dir);
  first_child_.shrink_to_fit();
  files_.shrink_to_fit();
  dirs_.shrink_to_fit();
}

NodeRef DirStructure::parent(NodeRef node) const {
  if (node == tree::kRoot || node.value() >= size()) return tree::kNoNode;
  const auto dirs_end = first_child_.end() - 1;
  const auto after = std::upper_bound(first_child_.begin(), dirs_end, node.value());
  const auto dir = static_cast<std::uint32_t>(after - first_child_.begin()) - 1;
  return NodeRef(static_cast<std::uint32_t>(is_dir_.select(dir)));
}

void DirStructure::add_bytes(FieldBytes& bytes) const {
  bytes.structure += is_dir_.bytes() + capacity_bytes(first_child_);
  bytes.counts += capacity_bytes(files_) + capacity_bytes(dirs_);
}

}  // namespace maior::layout
