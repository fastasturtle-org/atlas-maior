#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include "tree/tree.h"

namespace maior::tree {

// Takes nodes in any order where a parent comes before its children, and makes the final tree:
// subtree totals, children sorted by size, breadth-first order. The refs that add() returns
// belong to the builder, not to the built tree. All memory, the tree's and the builder's own,
// comes from the given resource.
class TreeBuilder {
 public:
  explicit TreeBuilder(std::string_view root_name, std::uint64_t root_allocated = 0,
                       std::pmr::memory_resource* memory = std::pmr::get_default_resource());

  void reserve(std::size_t nodes, std::size_t name_bytes, std::size_t folders = 0,
               std::size_t hard_links = 0);

  // The scanned root first, then each directory as it is added.
  void record_folder(NodeRef node, os::FileIdentity identity);
  // In insertion order, including the name that received the allocation.
  void record_hard_link(NodeRef node, os::FileIdentity identity, std::uint64_t logical);

  // Sizes and times are the node's own; for a directory, of the directory itself.
  NodeRef add(NodeRef parent, NodeKind kind, std::string_view name, std::uint64_t allocated,
              std::uint64_t logical, NodeTimes times = {});

  NodeRef add_dir(NodeRef parent, std::string_view name, std::uint64_t allocated = 0,
                  NodeTimes times = {}) {
    return add(parent, NodeKind::dir, name, allocated, 0, times);
  }
  NodeRef add_file(NodeRef parent, std::string_view name, std::uint64_t allocated,
                   std::uint64_t logical, NodeTimes times = {}) {
    return add(parent, NodeKind::file, name, allocated, logical, times);
  }

  void set_times(NodeRef node, NodeTimes times);
  // A file modified after the limit keeps its time but does not count for its directories.
  void set_time_limit(UnixTime limit) { time_limit_ = limit; }

  [[nodiscard]] std::size_t size() const { return entries_.size(); }

  [[nodiscard]] Tree build() &&;

 private:
  struct Entry {
    std::uint64_t allocated = 0;
    std::uint64_t logical = 0;
    std::uint32_t parent = 0;
    std::uint32_t name_offset = 0;
    std::uint32_t files = 0;
    std::uint32_t dirs = 0;
    NodeTimes times;
    NodeKind kind = NodeKind::file;
    bool has_file_time = false;  // modified is already the newest file time of the subtree
  };

  void take_newest_time(Entry& parent, const Entry& child) const;
  void add_totals();
  void index_link_folders();
  [[nodiscard]] std::pmr::vector<std::uint32_t> sorted_children(
      std::pmr::vector<std::uint32_t>& offsets) const;

  std::pmr::memory_resource* memory_;
  std::pmr::vector<Entry> entries_;
  std::pmr::string names_;
  FolderRecords folders_;
  HardLinks links_;
  UnixTime time_limit_ = kNoTime;
};

}  // namespace maior::tree
