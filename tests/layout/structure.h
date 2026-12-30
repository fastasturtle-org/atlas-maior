#pragma once

#include <cstdint>
#include <vector>

#include "layout/codec.h"
#include "layout/layout.h"

namespace maior::layout {

// Links, kind and the counts of the subtree, one array per field.
class PlainStructure {
 public:
  explicit PlainStructure(const tree::Tree& tree);

  [[nodiscard]] std::size_t size() const { return kind_.size(); }
  [[nodiscard]] NodeKind kind(NodeRef node) const {
    return static_cast<NodeKind>(kind_[node.value()]);
  }
  [[nodiscard]] ChildRange children(NodeRef node) const {
    const std::uint32_t first = first_child_[node.value()];
    return {first, first + child_count_[node.value()]};
  }
  [[nodiscard]] NodeRef parent(NodeRef node) const;
  [[nodiscard]] std::uint64_t files(NodeRef node) const { return files_[node.value()]; }
  [[nodiscard]] std::uint64_t dirs(NodeRef node) const { return dirs_[node.value()]; }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::vector<std::uint32_t> first_child_;
  std::vector<std::uint32_t> child_count_;
  std::vector<std::uint8_t> kind_;
  std::vector<std::uint32_t> files_;
  std::vector<std::uint32_t> dirs_;
};

// Only a directory has children and counts: a bit per node says which nodes are directories,
// and its rank indexes arrays with one entry per directory. In breadth-first order the children
// of directory d end where those of d + 1 start, so no count is kept.
class DirStructure {
 public:
  explicit DirStructure(const tree::Tree& tree);

  [[nodiscard]] std::size_t size() const { return is_dir_.size(); }
  [[nodiscard]] NodeKind kind(NodeRef node) const {
    return is_dir_.test(node.value()) ? NodeKind::dir : NodeKind::file;
  }
  [[nodiscard]] ChildRange children(NodeRef node) const {
    const std::uint32_t dir = is_dir_.rank(node.value());
    const std::uint32_t first = first_child_[dir];
    return {first, is_dir_.test(node.value()) ? first_child_[dir + 1] : first};
  }
  [[nodiscard]] NodeRef parent(NodeRef node) const;
  [[nodiscard]] std::uint64_t files(NodeRef node) const {
    return is_dir_.test(node.value()) ? files_[is_dir_.rank(node.value())] : 1;
  }
  [[nodiscard]] std::uint64_t dirs(NodeRef node) const {
    return is_dir_.test(node.value()) ? dirs_[is_dir_.rank(node.value())] : 0;
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  BitRank is_dir_;
  std::vector<std::uint32_t> first_child_;  // one more than directories: the end
  std::vector<std::uint32_t> files_;
  std::vector<std::uint32_t> dirs_;
};

}  // namespace maior::layout
