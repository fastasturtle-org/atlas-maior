#include "tree/builder.h"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "util/free_storage.h"
#include "util/saturate.h"

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace maior::tree {
namespace {

void prefetch(const void* address) {
#if defined(_MSC_VER) && defined(_M_X64)
  _mm_prefetch(static_cast<const char*>(address), _MM_HINT_T0);
#elif defined(_MSC_VER)
  (void)address;
#else
  __builtin_prefetch(address);
#endif
}

}  // namespace

TreeBuilder::TreeBuilder(std::string_view root_name, std::uint64_t root_allocated,
                         std::pmr::memory_resource* memory)
    : memory_(memory),
      entries_(memory),
      names_(memory),
      folders_(memory),
      links_{std::pmr::vector<HardLink>(memory), std::pmr::vector<std::uint32_t>(memory)} {
  entries_.push_back(Entry{.allocated = root_allocated, .kind = NodeKind::dir});
  names_.append(root_name);
  names_.push_back('\0');
}

void TreeBuilder::reserve(std::size_t nodes, std::size_t name_bytes, std::size_t folders,
                          std::size_t hard_links) {
  folders_.reserve(folders);
  links_.files.reserve(hard_links);
  entries_.reserve(nodes);
  names_.reserve(name_bytes);
}

void TreeBuilder::record_folder(NodeRef node, os::FileIdentity identity) {
  if (node.value() >= entries_.size() || entries_[node.value()].kind != NodeKind::dir) {
    throw std::invalid_argument("folder identity needs an existing directory");
  }
  const auto offset = entries_[node.value()].name_offset;
  if (!folders_.empty() && folders_.back().name_offset >= offset) {
    throw std::invalid_argument("record folder identities in insertion order");
  }
  folders_.push_back({identity.file_id, identity.dev, offset});
}

void TreeBuilder::record_hard_link(NodeRef node, os::FileIdentity identity, std::uint64_t logical) {
  const Entry& entry = entries_.at(node.value());
  if (entry.kind != NodeKind::file || !identity.file_id ||
      (!links_.files.empty() && links_.files.back().name_offset >= entry.name_offset))
    throw std::invalid_argument("record hard links in file insertion order");
  links_.files.push_back({entry.name_offset, identity.dev, identity.file_id, logical});
  if (links_.folders.empty() || links_.folders.back() != entry.parent)
    links_.folders.push_back(entry.parent);
}

// Convert direct parent indices to stable name offsets, including all ancestors.
void TreeBuilder::index_link_folders() {
  std::pmr::unordered_set<std::uint32_t> offsets(memory_);
  for (auto parent : links_.folders) {
    while (offsets.insert(entries_[parent].name_offset).second && parent != 0)
      parent = entries_[parent].parent;
  }
  links_.folders.assign(offsets.begin(), offsets.end());
  std::ranges::sort(links_.folders);
}

NodeRef TreeBuilder::add(NodeRef parent, NodeKind kind, std::string_view name,
                         std::uint64_t allocated, std::uint64_t logical, NodeTimes times) {
  if (parent.value() >= entries_.size() || entries_[parent.value()].kind != NodeKind::dir) {
    throw std::invalid_argument("tree parent must be a directory that was added before");
  }
  if (entries_.size() >= kNoNode.value() || names_.size() + name.size() + 1 > kNoNode.value()) {
    throw std::length_error("tree is too large");
  }
  const auto offset = static_cast<std::uint32_t>(names_.size());
  names_.append(name);
  names_.push_back('\0');
  entries_.push_back(Entry{.allocated = allocated,
                           .logical = logical,
                           .parent = parent.value(),
                           .name_offset = offset,
                           .files = kind == NodeKind::file ? 1U : 0U,
                           .times = times,
                           .kind = kind});
  return NodeRef(static_cast<std::uint32_t>(entries_.size() - 1));
}

void TreeBuilder::set_times(NodeRef node, NodeTimes times) {
  entries_.at(node.value()).times = times;
}

// The first file time replaces the directory's own time; later ones only raise it.
void TreeBuilder::take_newest_time(Entry& parent, const Entry& child) const {
  const bool has_time = child.kind == NodeKind::file
                            ? child.times.modified != kNoTime && child.times.modified <= time_limit_
                            : child.has_file_time;
  if (!has_time) return;
  if (!parent.has_file_time || child.times.modified > parent.times.modified) {
    parent.times.modified = child.times.modified;
  }
  parent.has_file_time = true;
}

// A parent always has a lower id than its children, so one pass from the end rolls each subtree
// into its parent.
void TreeBuilder::add_totals() {
  for (std::size_t i = entries_.size() - 1; i > 0; --i) {
    const Entry& child = entries_[i];
    Entry& parent = entries_[child.parent];
    take_newest_time(parent, child);
    parent.allocated = saturating_add(parent.allocated, child.allocated);
    parent.logical = saturating_add(parent.logical, child.logical);
    parent.files += child.files;
    parent.dirs += child.dirs + (child.kind == NodeKind::dir ? 1 : 0);
  }
}

// The children of entry i are result[offsets[i] .. offsets[i + 1]), largest first.
std::pmr::vector<std::uint32_t> TreeBuilder::sorted_children(
    std::pmr::vector<std::uint32_t>& offsets) const {
  offsets.assign(entries_.size() + 1, 0);
  for (std::size_t i = 1; i < entries_.size(); ++i) ++offsets[entries_[i].parent + 1];
  for (std::size_t i = 1; i < offsets.size(); ++i) offsets[i] += offsets[i - 1];

  std::pmr::vector<std::uint32_t> children(entries_.size(), memory_);
  std::pmr::vector<std::uint32_t> next(offsets.begin(), offsets.end() - 1, memory_);
  for (std::size_t i = 1; i < entries_.size(); ++i) {
    children[next[entries_[i].parent]++] = static_cast<std::uint32_t>(i);
  }

  const auto larger = [this](std::uint32_t a, std::uint32_t b) {
    const Entry& left = entries_[a];
    const Entry& right = entries_[b];
    if (left.allocated != right.allocated) return left.allocated > right.allocated;
    return std::string_view(names_.data() + left.name_offset) <
           std::string_view(names_.data() + right.name_offset);
  };
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    std::sort(children.begin() + offsets[i], children.begin() + offsets[i + 1], larger);
  }
  return children;
}

Tree TreeBuilder::build() && {
  if (!links_.files.empty()) index_link_folders();
  add_totals();
  std::pmr::vector<std::uint32_t> offsets(memory_);
  std::pmr::vector<std::uint32_t> children = sorted_children(offsets);

  // order[tree index] = builder index
  std::pmr::vector<std::uint32_t> order(entries_.size(), memory_);
  NodeColumns columns(entries_.size(), memory_);
  // A local copy, so that a store to the kind column (a byte, which may alias anything) does not
  // make the compiler load the array addresses again for each node.
  const NodeArrays out = columns;
  std::size_t next = 1;
  for (std::size_t index = 0; index < order.size(); ++index) {
    // The entries come in no useful order: ask for one 16 nodes ahead.
    if (index + 16 < next) {
      const std::uint32_t ahead = order[index + 16];
      prefetch(&entries_[ahead]);
      prefetch(&offsets[ahead]);
    }
    const std::uint32_t old = order[index];
    const Entry& entry = entries_[old];
    const std::uint32_t count = offsets[old + 1] - offsets[old];
    out.allocated[index] = entry.allocated;
    out.logical[index] = entry.logical;
    out.first_child[index] = static_cast<std::uint32_t>(next);
    out.child_count[index] = count;
    out.name_offset[index] = entry.name_offset;
    out.files[index] = entry.files;
    out.dirs[index] = entry.dirs;
    out.created[index] = entry.times.created;
    out.modified[index] = entry.times.modified;
    out.kind[index] = entry.kind;
    const std::span<const std::uint32_t> kids(children.data() + offsets[old], count);
    std::ranges::copy(kids, order.begin() + static_cast<std::ptrdiff_t>(next));
    next += count;
  }
  free_storage(order);
  free_storage(children);
  free_storage(offsets);
  free_storage(entries_);
  Buffer<char> names(std::span<const char>(names_), memory_);
  free_storage(names_);
  return Tree(std::move(columns), std::move(names), std::move(folders_), std::move(links_));
}

}  // namespace maior::tree
