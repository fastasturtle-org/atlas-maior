#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>

#include "tree/tree.h"
#include "util/saturate.h"

namespace maior::tree {
namespace {

struct Totals {
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint32_t files = 0;
  std::uint32_t dirs = 0;
  UnixTime modified = kNoTime;
};

// Only the mount, duplicate charges and their ancestors can change. Descending
// node ids let us finish each parent after all its children, as in TreeBuilder.
struct Branch {
  Branch(const Tree& input, std::pmr::memory_resource* memory) : tree(input), changed(memory) {}

  const Tree& tree;
  std::pmr::map<NodeRef, Totals, std::greater<>> changed;

  Totals totals(NodeRef node) const {
    const auto it = changed.find(node);
    if (it != changed.end()) return it->second;
    return {tree.allocated(node), tree.logical(node), static_cast<std::uint32_t>(tree.files(node)),
            static_cast<std::uint32_t>(tree.dirs(node)), tree.modified(node).value_or(kNoTime)};
  }

  void roll_up(NodeRef mount, std::stop_token stop) {
    for (auto& [node, total] : changed) {
      if (stop.stop_requested()) return;
      if (node != mount && tree.is_dir(node)) {
        auto own = tree.allocated(node);
        auto logical = tree.logical(node);
        total.modified = tree.modified(node).value_or(kNoTime);
        for (const NodeRef child : tree.children(node)) {
          if (stop.stop_requested()) return;
          // The old sums can be saturated. Subtract at most what is left.
          own -= std::min(own, tree.allocated(child));
          logical -= std::min(logical, tree.logical(child));
          const auto part = totals(child);
          total.allocated = saturating_add(total.allocated, part.allocated);
          total.logical = saturating_add(total.logical, part.logical);
          total.files += part.files;
          total.dirs += part.dirs + (tree.is_dir(child) ? 1 : 0);
        }
        total.allocated = saturating_add(total.allocated, own);
        total.logical = saturating_add(total.logical, logical);
      }
      if (node != kRoot) changed.try_emplace(tree.parent(node));
    }
  }
};

// Each scan already charged its first name. All new names have the same
// prefix, so comparing the old owner with the mount decides which charge stays.
void reconcile_links(Branch& base, NodeRef mount, Branch& added, std::pmr::memory_resource* memory,
                     std::stop_token stop) {
  if (!base.tree.has_hard_links(kRoot) || !added.tree.has_hard_links(kRoot)) return;

  using Key = std::pair<std::int32_t, std::uint64_t>;
  std::pmr::vector<NodeRef> pending(memory);
  const auto owners = [&](const Tree& tree, auto visit) {
    pending.push_back(kRoot);
    while (!pending.empty()) {
      const auto dir = pending.back();
      pending.pop_back();
      for (const auto child : tree.children(dir)) {
        if (stop.stop_requested()) return;
        if (tree.is_dir(child)) {
          if (tree.has_hard_links(child)) pending.push_back(child);
        } else if (tree.allocated(child) || tree.logical(child)) {
          if (const auto* link = tree.hard_link(child)) visit(Key{link->dev, link->file_id}, child);
        }
      }
    }
  };
  std::pmr::map<Key, NodeRef> incoming(memory);
  owners(added.tree, [&](Key key, NodeRef node) { incoming.emplace(key, node); });
  if (stop.stop_requested() || incoming.empty()) return;

  std::pmr::vector<std::string_view> prefix(memory), path(memory);
  const auto components = [&](NodeRef node, auto& names) {
    names.clear();
    for (; node != kRoot; node = base.tree.parent(node)) names.push_back(base.tree.name(node));
  };
  components(mount, prefix);
  owners(base.tree, [&](Key key, NodeRef node) {
    const auto it = incoming.find(key);
    if (it == incoming.end()) return;
    components(node, path);
    const bool old_first =
        std::lexicographical_compare(path.rbegin(), path.rend(), prefix.rbegin(), prefix.rend());
    Branch& branch = old_first ? added : base;
    const auto alias = old_first ? it->second : node;
    branch.changed.emplace(
        alias, Totals{.files = 1, .modified = branch.tree.modified(alias).value_or(kNoTime)});
  });
}

// The tree keeps a folder's own time when no file supplied one. Follow equal
// times to a file to distinguish this fallback from an actual newest file.
// This also respects the original scan's cutoff for implausible future times.
void update_times(Branch& base, NodeRef mount, const Tree& added, std::pmr::memory_resource* memory,
                  std::stop_token stop) {
  std::pmr::vector<NodeRef> pending(memory);
  const auto from_file = [&](const Tree& tree, NodeRef folder, NodeRef skip) {
    const auto time = tree.modified(folder);
    if (!time || !tree.files(folder)) return false;
    pending.clear();
    pending.push_back(folder);
    while (!pending.empty()) {
      const auto dir = pending.back();
      pending.pop_back();
      for (const auto child : tree.children(dir)) {
        if (stop.stop_requested()) return false;
        if (child == skip || tree.modified(child) != time) continue;
        if (!tree.is_dir(child)) return true;
        if (tree.files(child)) pending.push_back(child);
      }
    }
    return false;
  };
  if (!from_file(added, kRoot, kNoNode)) return;
  const auto newest = *added.modified(kRoot);
  // Below each parent the branch we just updated cannot have a newer file.
  for (auto child = mount; child != kRoot;) {
    const auto parent = base.tree.parent(child);
    if (base.tree.modified(parent) > newest && from_file(base.tree, parent, child)) break;
    if (stop.stop_requested()) return;
    base.changed.at(parent).modified = newest;
    child = parent;
  }
}

}  // namespace

Tree with_mount(const Tree& base, NodeRef empty_mount, const Tree& subtree,
                std::pmr::memory_resource* memory, std::stop_token stop) {
  if (stop.stop_requested()) return {};
  if (!base.contains(empty_mount) || empty_mount == kRoot || !base.is_dir(empty_mount) ||
      base.child_count(empty_mount) != 0) {
    throw std::invalid_argument("with_mount needs an empty directory below the root");
  }
  if (subtree.empty() || !subtree.is_dir(kRoot) || subtree.name(kRoot) != base.path(empty_mount))
    throw std::invalid_argument("with_mount needs a scan of the mount path");

  const auto size = base.size() + subtree.size() - 1;
  const auto root_bytes = subtree.name(kRoot).size() + 1;
  const auto name_bytes = base.names_->size() + subtree.names_->size() - root_bytes;
  if (size > kNoNode.value() || name_bytes > kNoNode.value())
    throw std::length_error("tree is too large");

  Branch original(base, memory);
  Branch added(subtree, memory);
  reconcile_links(original, empty_mount, added, memory, stop);
  added.roll_up(kNoNode, stop);
  if (stop.stop_requested()) return {};
  original.changed.emplace(empty_mount, added.totals(kRoot));
  original.roll_up(empty_mount, stop);
  if (stop.stop_requested()) return {};
  update_times(original, empty_mount, subtree, memory, stop);
  if (stop.stop_requested()) return {};

  // Keep the original name offsets. Append the new names except for the
  // absolute root path: its node uses the short name of the old mount.
  Buffer<char> names(name_bytes, memory);
  std::ranges::copy(*base.names_, names.begin());
  std::copy(subtree.names_->begin() + root_bytes, subtree.names_->end(),
            names.begin() + base.names_->size());
  const auto shift = static_cast<std::uint32_t>(base.names_->size() - root_bytes);
  const auto mount_offset = base.columns_.name_offset[empty_mount.value()];
  FolderRecords folders(memory);
  folders.reserve((base.folders_ ? base.folders_->size() : 0) +
                  (subtree.folders_ ? subtree.folders_->size() : 0));
  if (base.folders_) folders.assign(base.folders_->begin(), base.folders_->end());
  auto at = std::ranges::lower_bound(folders, mount_offset, {}, &FolderRecord::name_offset);
  if (at != folders.end() && at->name_offset == mount_offset) at = folders.erase(at);
  if (const auto root = subtree.folder_identity(kRoot))
    folders.insert(at, FolderRecord{root->file_id, root->dev, mount_offset});
  if (subtree.folders_) {
    for (auto record : *subtree.folders_) {
      if (stop.stop_requested()) return {};
      if (!record.name_offset) continue;
      record.name_offset += shift;
      folders.push_back(record);
    }
  }

  HardLinks links{std::pmr::vector<HardLink>(memory), std::pmr::vector<std::uint32_t>(memory)};
  if (base.links_) links = *base.links_;
  if (subtree.links_) {
    links.files.reserve(links.files.size() + subtree.links_->files.size());
    for (auto file : subtree.links_->files) {
      if (stop.stop_requested()) return {};
      file.name_offset += shift;
      links.files.push_back(file);
    }
    for (auto folder = empty_mount; folder != kNoNode && !base.has_hard_links(folder);
         folder = base.parent(folder))
      links.folders.push_back(base.columns_.name_offset[folder.value()]);
    std::ranges::sort(links.folders);
    for (const auto offset : subtree.links_->folders)
      if (offset) links.folders.push_back(offset + shift);
  }

  // A single breadth-first pass. Use the original ids below base.size(), then
  // the ids of the new children. The mount itself retains its original slot
  // in this temporary numbering, not necessarily in the sorted output.
  if (stop.stop_requested()) return {};
  Buffer<std::uint32_t> order(size, memory);
  NodeColumns columns(size, memory);
  const NodeArrays out = columns;
  const auto start = static_cast<std::uint32_t>(base.size() - 1);
  std::size_t next = 1;
  for (std::size_t i = 0; i < size; ++i) {
    if (stop.stop_requested()) return {};
    const auto id = order[i];
    const bool mount = id == empty_mount.value();
    const bool inside = id >= base.size() || mount;
    const auto& branch = inside ? added : original;
    const NodeRef node = mount ? kRoot : NodeRef(inside ? id - start : id);
    const Tree& tree = branch.tree;
    const auto total = branch.totals(node);
    out.name_offset[i] =
        mount ? mount_offset : tree.columns_.name_offset[node.value()] + (inside ? shift : 0);
    out.kind[i] = tree.kind(node);
    out.allocated[i] = total.allocated;
    out.logical[i] = total.logical;
    out.files[i] = total.files;
    out.dirs[i] = total.dirs;
    out.created[i] = tree.created(node).value_or(kNoTime);
    out.modified[i] = total.modified;
    out.first_child[i] = static_cast<std::uint32_t>(next);
    out.child_count[i] = static_cast<std::uint32_t>(tree.child_count(node));
    const auto begin = next;
    for (const auto child : tree.children(node)) order[next++] = child.value();
    if (next - begin > 1 && branch.changed.contains(node)) {
      std::sort(order.begin() + begin, order.begin() + next, [&](std::uint32_t a, std::uint32_t b) {
        const auto left = branch.totals(NodeRef(a)).allocated;
        const auto right = branch.totals(NodeRef(b)).allocated;
        if (left != right) return left > right;
        return tree.name(NodeRef(a)) < tree.name(NodeRef(b));
      });
    }
    if (inside) {
      for (auto k = begin; k < next; ++k) order[k] += start;
    }
  }
  return Tree(std::move(columns), std::move(names), std::move(folders), std::move(links));
}

}  // namespace maior::tree
