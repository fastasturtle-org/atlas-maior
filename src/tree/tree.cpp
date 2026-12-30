#include "tree/tree.h"

#include <algorithm>
#include <utility>

namespace maior::tree {

ChildRange ChildRange::slice(std::size_t offset, std::size_t count) const {
  const std::size_t first = std::min(offset, size());
  const std::size_t last = first + std::min(count, size() - first);
  return ChildRange(begin_ + static_cast<std::uint32_t>(first),
                    begin_ + static_cast<std::uint32_t>(last));
}

NodeColumns::NodeColumns(std::size_t size, std::pmr::memory_resource* memory) {
  if (size == 0) return;
  constexpr std::size_t kNodeBytes = sizeof(std::uint64_t) * 2 + sizeof(std::uint32_t) * 5 +
                                     sizeof(UnixTime) * 2 + sizeof(NodeKind);
  const std::size_t bytes = size * kNodeBytes;
  block_ = {static_cast<std::byte*>(memory->allocate(bytes, alignof(std::uint64_t))),
            BlockRelease{.memory = memory, .bytes = bytes}};
  // Widest first, so that every column is aligned.
  std::byte* at = block_.get();
  const auto take = [&]<class T>(std::span<T>& column) {
    column = std::span(reinterpret_cast<T*>(at), size);
    at += size * sizeof(T);
  };
  take(allocated);
  take(logical);
  take(first_child);
  take(child_count);
  take(name_offset);
  take(files);
  take(dirs);
  take(created);
  take(modified);
  take(kind);
}

void BlockRelease::operator()(std::byte* block) const {
  memory->deallocate(block, bytes, alignof(std::uint64_t));
}

Tree::Tree(NodeColumns columns, Buffer<char> names, FolderRecords folders, HardLinks links)
    : Tree(std::move(columns), std::make_shared<const Buffer<char>>(std::move(names)),
           folders.empty() ? nullptr : std::make_shared<const FolderRecords>(std::move(folders)),
           links.files.empty() ? nullptr : std::make_shared<const HardLinks>(std::move(links))) {}

Tree::Tree(NodeColumns columns, std::shared_ptr<const Buffer<char>> names,
           std::shared_ptr<const FolderRecords> folders, std::shared_ptr<const HardLinks> links)
    : columns_(std::move(columns)),
      names_(std::move(names)),
      folders_(std::move(folders)),
      links_(std::move(links)) {}

std::optional<os::FileIdentity> Tree::folder_identity(NodeRef node) const {
  if (!folders_ || !contains(node) || !is_dir(node)) return std::nullopt;
  const auto offset = columns_.name_offset[node.value()];
  const auto it = std::ranges::lower_bound(*folders_, offset, {}, &FolderRecord::name_offset);
  if (it == folders_->end() || it->name_offset != offset || !it->file_id) return std::nullopt;
  return os::FileIdentity{it->dev, it->file_id};
}

const HardLink* Tree::hard_link(NodeRef node) const {
  if (!links_ || !contains(node) || is_dir(node)) return nullptr;
  const auto offset = columns_.name_offset[node.value()];
  const auto it = std::ranges::lower_bound(links_->files, offset, {}, &HardLink::name_offset);
  return it != links_->files.end() && it->name_offset == offset ? &*it : nullptr;
}

bool Tree::has_hard_links(NodeRef node) const {
  if (!links_ || !contains(node)) return false;
  if (!is_dir(node)) return hard_link(node) != nullptr;
  return std::ranges::binary_search(links_->folders, columns_.name_offset[node.value()]);
}

ChildRange Tree::next_level(ChildRange level) const {
  if (level.empty()) return {};
  const std::uint32_t first = (*level.begin()).value();
  const std::uint32_t last = first + static_cast<std::uint32_t>(level.size()) - 1;
  return ChildRange(columns_.first_child[first],
                    columns_.first_child[last] + columns_.child_count[last]);
}

// In breadth-first order first_child never goes down, and a childless node gets the first_child
// of the next node. So the parent of a node is the last node whose first_child is not above it.
NodeRef Tree::parent(NodeRef node) const {
  if (node == kRoot || !contains(node)) return kNoNode;
  const std::uint32_t index = node.value();
  const std::uint32_t* begin = columns_.first_child.data();
  const std::uint32_t* after = std::upper_bound(begin, begin + index, index);
  return NodeRef(static_cast<std::uint32_t>(after - begin) - 1);
}

std::vector<NodeRef> Tree::ancestors(NodeRef node) const {
  std::vector<NodeRef> chain;
  for (NodeRef current = parent(node); current != kNoNode; current = parent(current)) {
    chain.push_back(current);
  }
  std::ranges::reverse(chain);
  return chain;
}

std::string Tree::path(NodeRef node) const {
  std::string text;
  for (const NodeRef part : ancestors(node)) {
    text += name(part);
    if (!text.ends_with('/')) text += '/';
  }
  text += name(node);
  return text;
}

std::size_t Tree::memory_bytes() const {
  const std::size_t names = names_ ? names_->size() : 0;
  const auto folders = folders_ ? folders_->capacity() * sizeof(FolderRecord) : 0;
  const auto links = links_ ? links_->files.capacity() * sizeof(HardLink) +
                                  links_->folders.capacity() * sizeof(std::uint32_t)
                            : 0;
  return columns_.memory_bytes() + names + folders + links;
}

}  // namespace maior::tree
