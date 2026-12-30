#pragma once

#include <string>
#include <string_view>

#include "layout/layout.h"
#include "layout/tree_dump.h"

namespace maior::layout {

// The product layout: one array per field (tree::NodeColumns), NUL-terminated names in one
// buffer.
class Baseline {
 public:
  static constexpr std::string_view kName = "baseline";

  explicit Baseline(const tree::Tree& reference) : tree_(copy_tree(reference)) {
    for (std::uint32_t i = 0; i < tree_.size(); ++i)
      name_bytes_ += tree_.name(NodeRef(i)).size() + 1;
  }

  [[nodiscard]] std::size_t size() const { return tree_.size(); }
  [[nodiscard]] NodeKind kind(NodeRef node) const { return tree_.kind(node); }
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const { return tree_.allocated(node); }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const { return tree_.logical(node); }
  [[nodiscard]] std::uint64_t files(NodeRef node) const { return tree_.files(node); }
  [[nodiscard]] std::uint64_t dirs(NodeRef node) const { return tree_.dirs(node); }
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const { return tree_.created(node); }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return tree_.modified(node);
  }
  [[nodiscard]] ChildRange children(NodeRef node) const { return tree_.children(node); }
  [[nodiscard]] ChildRange next_level(ChildRange range) const { return tree_.next_level(range); }
  [[nodiscard]] NodeRef parent(NodeRef node) const { return tree_.parent(node); }
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& /*scratch*/) const {
    return tree_.name(node);
  }

  // Padding is what the tree takes beyond its fields.
  [[nodiscard]] FieldBytes bytes() const {
    const std::size_t n = tree_.size();
    FieldBytes bytes{.structure = n * 9,  // first_child, child_count, kind
                     .allocated = n * 8,
                     .logical = n * 8,
                     .counts = n * 8,
                     .times = n * 8,
                     .names = n * 4 + name_bytes_};
    bytes.padding = tree_.memory_bytes() - bytes.total();
    return bytes;
  }

  [[nodiscard]] const tree::Tree& tree() const { return tree_; }

 private:
  tree::Tree tree_;
  std::size_t name_bytes_ = 0;
};

}  // namespace maior::layout
