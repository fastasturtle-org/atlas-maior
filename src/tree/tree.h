#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "util/buffer.h"
#include "util/file_identity.h"
#include "util/function_ref.h"
#include "util/unix_time.h"

namespace maior::tree {

// A node of one tree, opaque outside this module: no arithmetic, only compare and value() for
// the wire. Valid only with the tree (or builder) that made it.
class NodeRef {
 public:
  constexpr NodeRef() = default;
  constexpr explicit NodeRef(std::uint32_t value) : value_(value) {}

  [[nodiscard]] constexpr std::uint32_t value() const { return value_; }

  constexpr auto operator<=>(const NodeRef&) const = default;

 private:
  std::uint32_t value_ = std::numeric_limits<std::uint32_t>::max();
};

inline constexpr NodeRef kRoot{0};
inline constexpr NodeRef kNoNode{};

enum class NodeKind : std::uint8_t { file = 0, dir = 1 };

// Breadth-first order with sorted children: the children of a node are one contiguous index
// range, largest first. One array per field, all of the same length; there is no parent column,
// see Tree::parent.
struct NodeArrays {
  std::span<std::uint64_t> allocated;  // whole subtree
  std::span<std::uint64_t> logical;
  std::span<std::uint32_t> first_child;
  std::span<std::uint32_t> child_count;
  std::span<std::uint32_t> name_offset;
  std::span<std::uint32_t> files;  // in the subtree; 1 for a file
  std::span<std::uint32_t> dirs;   // in the subtree, not counting the node itself
  // A directory's modified is the newest of the files in its subtree, or its own time if none
  // of them has one.
  std::span<UnixTime> created;
  std::span<UnixTime> modified;
  std::span<NodeKind> kind;
};

struct BlockRelease {
  std::pmr::memory_resource* memory = nullptr;
  std::size_t bytes = 0;
  void operator()(std::byte* block) const;
};

// The arrays of a tree in one block. They are not zeroed: the maker writes every field of every
// node. A move leaves no arrays behind.
class NodeColumns : public NodeArrays {
 public:
  NodeColumns() = default;
  explicit NodeColumns(std::size_t size,
                       std::pmr::memory_resource* memory = std::pmr::get_default_resource());
  NodeColumns(NodeColumns&& other) noexcept
      : NodeArrays(std::exchange<NodeArrays>(other, {})), block_(std::move(other.block_)) {}
  NodeColumns& operator=(NodeColumns&& other) noexcept {
    static_cast<NodeArrays&>(*this) = std::exchange<NodeArrays>(other, {});
    block_ = std::move(other.block_);
    return *this;
  }

  [[nodiscard]] std::size_t size() const { return kind.size(); }
  [[nodiscard]] std::size_t memory_bytes() const { return block_.get_deleter().bytes; }

 private:
  std::unique_ptr<std::byte[], BlockRelease> block_;
};

// The times of one node, as the builder takes them.
struct NodeTimes {
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;

  bool operator==(const NodeTimes&) const = default;
};

class ChildRange {
 public:
  class Iterator {
   public:
    using value_type = NodeRef;
    using difference_type = std::ptrdiff_t;

    Iterator() = default;
    explicit Iterator(std::uint32_t index) : index_(index) {}

    NodeRef operator*() const { return NodeRef(index_); }
    Iterator& operator++() {
      ++index_;
      return *this;
    }
    Iterator operator++(int) {
      const Iterator old = *this;
      ++index_;
      return old;
    }
    bool operator==(const Iterator&) const = default;

   private:
    std::uint32_t index_ = 0;
  };

  ChildRange() = default;
  ChildRange(std::uint32_t begin, std::uint32_t end) : begin_(begin), end_(end) {}

  [[nodiscard]] Iterator begin() const { return Iterator(begin_); }
  [[nodiscard]] Iterator end() const { return Iterator(end_); }
  [[nodiscard]] std::size_t size() const { return end_ - begin_; }
  [[nodiscard]] bool empty() const { return begin_ == end_; }
  // Clamped to the range.
  [[nodiscard]] ChildRange slice(std::size_t offset, std::size_t count) const;

 private:
  std::uint32_t begin_ = 0;
  std::uint32_t end_ = 0;
};

struct Pruned;
class Tree;

// A part to remove: a node, and the nodes inside it that stay.
struct Cut {
  NodeRef node;
  std::vector<NodeRef> kept;  // strictly inside node, none inside another
};

// Keep only distinct, outermost descendants of the cut node, in first occurrence order.
// Callers resolve paths against the appropriate scan before passing their candidates.
void normalize_kept(const Tree& tree, NodeRef node, std::vector<NodeRef>& kept);

// The tree without the cuts (none the root, none inside another): a new tree that shares the
// names. Kept nodes stay whole, and so do the folders on the way to them and the cut node that
// holds them, with only what is left in their totals. A surviving hard link can gain the
// allocation of a removed name. Children stay sorted and directory times stay as they were.
[[nodiscard]] Pruned without_parts(
    const Tree& tree, std::span<const Cut> cuts,
    std::pmr::memory_resource* memory = std::pmr::get_default_resource());

// What without_parts takes from the tree for one cut: the sums of the removed subtrees. The kept
// nodes, the folders on the way to them and a cut node that holds them stay with their own size.
struct CutSize {
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint64_t files = 0;
  bool hard_links = false;
};
// Optionally report each folder strictly between the cut and a kept node, once, with the
// amount removed below it. A folder with no removable children contributes zero.
using CutFolder = FunctionRef<void(NodeRef, const CutSize&)>;
[[nodiscard]] CutSize removed_by(const Tree& tree, const Cut& cut,
                                 std::optional<CutFolder> report = std::nullopt);

// without_parts with one cut and nothing kept.
[[nodiscard]] Pruned without_subtree(
    const Tree& tree, NodeRef node,
    std::pmr::memory_resource* memory = std::pmr::get_default_resource());

// Replace a skipped mount with a scan of that exact path. Both inputs stay valid.
// Node ids belong to the new tree. Cancellation returns an empty tree.
[[nodiscard]] Tree with_mount(const Tree& base, NodeRef empty_mount, const Tree& subtree,
                              std::pmr::memory_resource* memory, std::stop_token stop);

// Name offsets survive sorting and pruning. A file needs no extra column.
struct FolderRecord {
  std::uint64_t file_id;
  std::int32_t dev;
  std::uint32_t name_offset;
};
static_assert(sizeof(FolderRecord) == 16);
using FolderRecords = std::pmr::vector<FolderRecord>;

// Only names of repeated files and their containing folders need this index.
struct HardLink {
  std::uint32_t name_offset;
  std::int32_t dev;
  std::uint64_t file_id;
  std::uint64_t logical;
};

struct HardLinks {
  std::pmr::vector<HardLink> files;
  std::pmr::vector<std::uint32_t> folders;
};

class Tree {
 public:
  Tree() = default;
  // Names are NUL-terminated in one buffer. TreeBuilder makes valid input.
  Tree(NodeColumns columns, Buffer<char> names, FolderRecords folders = {}, HardLinks links = {});

  [[nodiscard]] std::optional<os::FileIdentity> folder_identity(NodeRef node) const;
  [[nodiscard]] const HardLink* hard_link(NodeRef node) const;
  [[nodiscard]] bool has_hard_links(NodeRef node) const;

  [[nodiscard]] std::size_t size() const { return columns_.size(); }
  [[nodiscard]] bool empty() const { return size() == 0; }
  [[nodiscard]] bool contains(NodeRef node) const { return node.value() < size(); }

  [[nodiscard]] std::string_view name(NodeRef node) const {
    return names_->data() + columns_.name_offset[node.value()];
  }
  [[nodiscard]] NodeKind kind(NodeRef node) const { return columns_.kind[node.value()]; }
  [[nodiscard]] bool is_dir(NodeRef node) const { return kind(node) == NodeKind::dir; }
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const {
    return columns_.allocated[node.value()];
  }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const { return columns_.logical[node.value()]; }
  [[nodiscard]] std::uint64_t files(NodeRef node) const { return columns_.files[node.value()]; }
  [[nodiscard]] std::uint64_t dirs(NodeRef node) const { return columns_.dirs[node.value()]; }
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const {
    return known_time(columns_.created[node.value()]);
  }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return known_time(columns_.modified[node.value()]);
  }

  [[nodiscard]] std::size_t child_count(NodeRef node) const {
    return columns_.child_count[node.value()];
  }
  [[nodiscard]] ChildRange children(NodeRef node) const {
    const std::uint32_t first = columns_.first_child[node.value()];
    return ChildRange(first, first + columns_.child_count[node.value()]);
  }
  // In breadth-first order the children of a run of nodes are one run too: the next level of a
  // subtree. Start with the range of one node and repeat until empty to visit the subtree.
  [[nodiscard]] ChildRange next_level(ChildRange level) const;
  [[nodiscard]] NodeRef parent(NodeRef node) const;
  // Root first; the node itself is not included.
  [[nodiscard]] std::vector<NodeRef> ancestors(NodeRef node) const;
  // The root's name is the scanned path, so this is an absolute path.
  [[nodiscard]] std::string path(NodeRef node) const;

  [[nodiscard]] std::size_t memory_bytes() const;

 private:
  friend Pruned without_parts(const Tree&, std::span<const Cut>, std::pmr::memory_resource*);
  friend Tree with_mount(const Tree&, NodeRef, const Tree&, std::pmr::memory_resource*,
                         std::stop_token);

  Tree(NodeColumns columns, std::shared_ptr<const Buffer<char>> names,
       std::shared_ptr<const FolderRecords> folders, std::shared_ptr<const HardLinks> links);
  void prune_links(HardLinks kept, std::pmr::vector<std::uint32_t> gone,
                   std::span<const std::uint32_t> changed);

  NodeColumns columns_;
  // Shared with the trees made by without_subtree; names never change.
  std::shared_ptr<const Buffer<char>> names_;
  std::shared_ptr<const FolderRecords> folders_;
  std::shared_ptr<const HardLinks> links_;
};

struct Pruned {
  Tree tree;
  NodeRef parent;  // of the node of the first cut, in the new tree
  // old_of_new[new id] = old id: for columns kept outside the tree.
  Buffer<std::uint32_t> old_of_new;
  bool split_hard_links = false;  // a file has both removed and surviving names
};

}  // namespace maior::tree
