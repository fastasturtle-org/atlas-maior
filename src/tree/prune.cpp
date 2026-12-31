#include <algorithm>
#include <functional>
#include <numeric>
#include <optional>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "tree/tree.h"
#include "util/saturate.h"

namespace maior::tree {
namespace {

struct Adjustment {
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::uint32_t files = 0;
  std::uint32_t dirs = 0;
  std::uint64_t gained_allocated = 0;
  std::uint64_t gained_logical = 0;

  Adjustment& operator+=(const Adjustment& other) {
    allocated = saturating_add(allocated, other.allocated);
    logical = saturating_add(logical, other.logical);
    files += other.files;
    dirs += other.dirs;
    gained_allocated = saturating_add(gained_allocated, other.gained_allocated);
    gained_logical = saturating_add(gained_logical, other.gained_logical);
    return *this;
  }

  std::uint64_t allocated_after(std::uint64_t before) const {
    return saturating_add(before - allocated, gained_allocated);
  }
};

std::size_t subtree_size(const Tree& tree, NodeRef node) {
  std::size_t count = 1;
  for (ChildRange level = tree.children(node); !level.empty(); level = tree.next_level(level)) {
    count += level.size();
  }
  return count;
}

Adjustment whole(const Tree& tree, NodeRef node) {
  return Adjustment{
      .allocated = tree.allocated(node),
      .logical = tree.logical(node),
      .files = static_cast<std::uint32_t>(tree.files(node)),
      .dirs = static_cast<std::uint32_t>(tree.dirs(node) + (tree.is_dir(node) ? 1 : 0))};
}

[[noreturn]] void bad_cuts(const char* why) {
  throw std::invalid_argument(std::string("without_parts: ") + why);
}

bool has_ancestor(const Tree& tree, NodeRef node, const std::unordered_set<std::uint32_t>& set) {
  for (NodeRef up = tree.parent(node); up != kNoNode; up = tree.parent(up)) {
    if (set.contains(up.value())) return true;
  }
  return false;
}

// Only the paths to kept nodes need individual sizes. An entire removable subtree, even in a
// folder with millions of children, contributes its scan totals in one step.
struct KeptPaths {
  std::unordered_set<std::uint32_t> kept;
  std::unordered_map<std::uint32_t, CutSize> folders;
  std::vector<NodeRef> order;  // parents before children

  KeptPaths(const Tree& tree, const Cut& cut) {
    for (const NodeRef node : cut.kept) {
      if (!tree.contains(node) || node == cut.node) bad_cuts("a kept node is unknown");
      kept.insert(node.value());
    }
    folders.try_emplace(cut.node.value());
    order.push_back(cut.node);
    for (const NodeRef node : cut.kept) {
      const auto first = order.size();
      NodeRef up = tree.parent(node);
      for (; up != kNoNode; up = tree.parent(up)) {
        if (kept.contains(up.value())) bad_cuts("a kept node is inside another");
        if (!folders.try_emplace(up.value()).second) break;  // Already traced to the cut.
        order.push_back(up);
      }
      if (up == kNoNode) bad_cuts("a kept node is outside its cut");
      std::reverse(order.begin() + static_cast<std::ptrdiff_t>(first), order.end());
    }
  }

  void removed_children(const Tree& tree, NodeRef folder, auto visit) const {
    for (const NodeRef child : tree.children(folder)) {
      if (!folders.contains(child.value()) && !kept.contains(child.value())) visit(child);
    }
  }
};

// What goes: the tops of the removed subtrees. A cut without kept nodes is one top; with kept
// nodes, each child of a folder on the way that is neither kept nor on the way is one.
class Plan {
 public:
  Plan(const Tree& tree, std::span<const Cut> cuts) : tree_(tree) {
    std::unordered_set<std::uint32_t> cut_nodes;
    for (const Cut& cut : cuts) {
      if (cut.node == kRoot || !tree.contains(cut.node)) bad_cuts("a cut is the root or unknown");
      if (!cut_nodes.insert(cut.node.value()).second) bad_cuts("a cut is given twice");
    }
    for (const Cut& cut : cuts) {
      if (has_ancestor(tree, cut.node, cut_nodes)) bad_cuts("a cut is inside another");
      add(cut);
    }
  }

  [[nodiscard]] const std::vector<NodeRef>& tops() const { return tops_; }
  [[nodiscard]] bool is_top(NodeRef node) const { return top_set_.contains(node.value()); }
  [[nodiscard]] bool removes_hard_links() const {
    return tree_.has_hard_links(kRoot) &&
           std::ranges::any_of(tops_, [&](NodeRef node) { return tree_.has_hard_links(node); });
  }

 private:
  void add(const Cut& cut) {
    if (cut.kept.empty()) {
      add_top(cut.node);
      return;
    }
    const KeptPaths paths(tree_, cut);
    for (const NodeRef folder : paths.order) {
      paths.removed_children(tree_, folder, [&](NodeRef child) { add_top(child); });
    }
  }

  void add_top(NodeRef node) {
    tops_.push_back(node);
    top_set_.insert(node.value());
  }

  const Tree& tree_;
  std::vector<NodeRef> tops_;
  std::unordered_set<std::uint32_t> top_set_;
};

using Key = std::pair<std::int32_t, std::uint64_t>;

struct Transfer {
  NodeRef from;
  NodeRef to;
};

struct LinkPlan {
  std::pmr::vector<std::uint32_t> gone;
  HardLinks kept;
  std::pmr::vector<Transfer> transfers;
  bool split = false;
};

struct RemovedLink {
  Key key;
  NodeRef charged;
  NodeRef survivor;
  auto operator<=>(const RemovedLink&) const = default;
};

struct Candidate {
  std::uint32_t offset;
  RemovedLink* group;
};

// Only names in the candidate table can receive a transfer. Their offsets are in
// insertion order, whereas nodes in the current tree are in decreasing size order.
void find_survivors(const Tree& tree, const Plan& plan, std::span<const std::uint32_t> offsets,
                    std::span<const Candidate> candidates, std::pmr::vector<NodeRef>& pending) {
  std::vector<std::string_view> left, right;
  const auto components = [&](NodeRef node, std::vector<std::string_view>& out) {
    out.clear();
    for (; node != kRoot; node = tree.parent(node)) out.push_back(tree.name(node));
  };
  // Compare components as in the scan: "a/file" comes before "a.bin".
  const auto earlier = [&](NodeRef a, NodeRef b) {
    components(a, left);
    components(b, right);
    return std::lexicographical_compare(left.rbegin(), left.rend(), right.rbegin(), right.rend());
  };
  auto remaining = candidates.size();
  pending.push_back(kRoot);
  while (!pending.empty()) {
    const NodeRef folder = pending.back();
    pending.pop_back();
    for (const NodeRef child : tree.children(folder)) {
      if (tree.is_dir(child)) {
        if (tree.has_hard_links(child) && !plan.is_top(child)) pending.push_back(child);
        continue;
      }
      const auto offset = offsets[child.value()];
      const auto it = std::ranges::lower_bound(candidates, offset, {}, &Candidate::offset);
      if (it == candidates.end() || it->offset != offset) continue;
      auto& to = it->group->survivor;
      if (to == kNoNode || earlier(child, to)) to = child;
      if (--remaining == 0) return;
    }
  }
  throw std::logic_error("missing surviving hard link");
}

LinkPlan plan_links(const Tree& tree, const Plan& plan, const HardLinks& links,
                    std::span<const std::uint32_t> offsets, std::pmr::memory_resource* memory) {
  LinkPlan result{std::pmr::vector<std::uint32_t>(memory),
                  {std::pmr::vector<HardLink>(memory), std::pmr::vector<std::uint32_t>(memory)},
                  std::pmr::vector<Transfer>(memory)};
  std::pmr::vector<RemovedLink> removed(memory);
  std::pmr::vector<NodeRef> pending(memory);
  const auto collect = [&](NodeRef node) {
    if (tree.is_dir(node)) {
      if (!tree.has_hard_links(node)) return;
      pending.push_back(node);
    } else {
      const auto* link = tree.hard_link(node);
      if (!link) return;
      const bool charged = tree.allocated(node) || tree.logical(node);
      removed.push_back({{link->dev, link->file_id}, charged ? node : kNoNode, kNoNode});
    }
    result.gone.push_back(offsets[node.value()]);
  };
  for (const NodeRef top : plan.tops()) collect(top);
  while (!pending.empty()) {
    const NodeRef folder = pending.back();
    pending.pop_back();
    for (const NodeRef child : tree.children(folder)) collect(child);
  }
  if (removed.size() == links.files.size()) return result;

  std::ranges::sort(result.gone);
  // kNoNode sorts last, so a charged name comes first among removals of the same file.
  std::ranges::sort(removed);
  std::pmr::vector<Candidate> candidates(memory);
  result.kept.files.reserve(links.files.size() - removed.size());
  for (const HardLink& link : links.files) {
    if (std::ranges::binary_search(result.gone, link.name_offset)) continue;
    result.kept.files.push_back(link);
    const Key key{link.dev, link.file_id};
    const auto it = std::ranges::lower_bound(removed, key, {}, &RemovedLink::key);
    if (it == removed.end() || it->key != key) continue;
    result.split = true;
    if (it->charged != kNoNode) candidates.push_back({link.name_offset, &*it});
  }
  if (candidates.empty()) return result;
  find_survivors(tree, plan, offsets, candidates, pending);
  for (const auto& link : removed) {
    if (link.survivor != kNoNode) result.transfers.push_back({link.charged, link.survivor});
  }
  return result;
}

// A child has a larger index than its parent, so the largest index goes up first.
std::unordered_map<std::uint32_t, Adjustment> adjustments(const Tree& tree, const Plan& plan,
                                                          const std::optional<LinkPlan>& links) {
  std::unordered_map<std::uint32_t, Adjustment> result;
  std::priority_queue<std::uint32_t> todo;
  const auto add = [&](NodeRef node, const Adjustment& part) {
    auto [place, added] = result.try_emplace(node.value());
    place->second += part;
    if (added) todo.push(node.value());
  };
  for (const NodeRef top : plan.tops()) add(tree.parent(top), whole(tree, top));
  if (links) {
    for (const auto& move : links->transfers) {
      add(move.to, {.gained_allocated = tree.allocated(move.from),
                    .gained_logical = tree.logical(move.from)});
    }
  }
  while (!todo.empty()) {
    const NodeRef node(todo.top());
    todo.pop();
    if (node != kRoot) add(tree.parent(node), result.at(node.value()));
  }
  return result;
}

}  // namespace

void Tree::prune_links(HardLinks kept, std::pmr::vector<std::uint32_t> gone,
                       std::span<const std::uint32_t> changed) {
  if (kept.files.empty()) {
    links_.reset();
    return;
  }

  // Changed ancestors are in breadth-first order in the new tree. Clear their markers
  // from the bottom up, maintaining descending node ids for child lookups.
  std::pmr::vector<std::uint32_t> cleared(gone.get_allocator());
  const auto still_linked = [&](NodeRef child) {
    return has_hard_links(child) &&
           !std::ranges::binary_search(cleared, child.value(), std::greater{});
  };
  for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
    const NodeRef node(*it);
    if (is_dir(node) && has_hard_links(node) &&
        std::ranges::none_of(children(node), still_linked)) {
      cleared.push_back(*it);
      gone.push_back(columns_.name_offset[*it]);
    }
  }

  std::ranges::sort(gone);
  const auto removed_folders = gone.size() - (links_->files.size() - kept.files.size());
  kept.folders.reserve(links_->folders.size() - removed_folders);
  for (const auto offset : links_->folders) {
    if (!std::ranges::binary_search(gone, offset)) kept.folders.push_back(offset);
  }
  links_ = std::make_shared<const HardLinks>(std::move(kept));
}

// One breadth-first pass, as the builder's: each kept node is copied with its new first child.
// Only nodes with changed totals need a new child order: the tops go, and the rest is sorted
// again by the new sizes.
Pruned without_parts(const Tree& tree, std::span<const Cut> cuts,
                     std::pmr::memory_resource* memory) {
  if (cuts.empty()) bad_cuts("no cut");
  const Plan plan(tree, cuts);
  std::optional<LinkPlan> links;
  if (plan.removes_hard_links())
    links.emplace(plan_links(tree, plan, *tree.links_, tree.columns_.name_offset, memory));
  const auto deltas = adjustments(tree, plan, links);
  std::vector<bool> affected(tree.size());
  for (const auto& [node, part] : deltas) affected[node] = true;
  std::size_t removed = 0;
  for (const NodeRef top : plan.tops()) removed += subtree_size(tree, top);
  const std::size_t size = tree.size() - removed;
  const NodeRef watched = tree.parent(cuts.front().node);

  const auto allocated_after = [&](std::uint32_t node) {
    const std::uint64_t allocated = tree.allocated(NodeRef(node));
    return affected[node] ? deltas.at(node).allocated_after(allocated) : allocated;
  };
  Buffer<std::uint32_t> order(size, memory);
  NodeColumns columns(size, memory);
  const NodeArrays out = columns;
  const NodeArrays from = tree.columns_;
  std::vector<std::uint32_t> kids;
  std::vector<std::uint32_t> changed;  // new ids of the nodes with adjusted totals
  std::size_t next = 1;
  NodeRef parent = kNoNode;
  for (std::size_t index = 0; index < size; ++index) {
    const std::uint32_t old = order[index];
    const ChildRange range = tree.children(NodeRef(old));
    std::uint32_t count = static_cast<std::uint32_t>(range.size());
    if (affected[old]) {
      changed.push_back(static_cast<std::uint32_t>(index));
      kids.clear();
      for (const NodeRef child : range) {
        if (!plan.is_top(child)) kids.push_back(child.value());
      }
      std::ranges::sort(kids, [&](std::uint32_t a, std::uint32_t b) {
        const std::uint64_t left = allocated_after(a);
        const std::uint64_t right = allocated_after(b);
        if (left != right) return left > right;
        return tree.name(NodeRef(a)) < tree.name(NodeRef(b));
      });
      std::ranges::copy(kids, order.begin() + next);
      count = static_cast<std::uint32_t>(kids.size());
    } else {
      std::iota(order.begin() + next, order.begin() + next + range.size(),
                (*range.begin()).value());
    }
    if (NodeRef(old) == watched) parent = NodeRef(static_cast<std::uint32_t>(index));
    out.first_child[index] = static_cast<std::uint32_t>(next);
    out.child_count[index] = count;
    next += count;
  }
  // The other fields as they were. Old ids mostly follow one another, so they are copied in runs.
  for (std::size_t begin = 0; begin < size;) {
    std::size_t end = begin + 1;
    while (end < size && order[end] == order[end - 1] + 1) ++end;
    const auto copy = [&](auto to, auto source) {
      std::copy_n(source.data() + order[begin], end - begin, to.data() + begin);
    };
    copy(out.allocated, from.allocated);
    copy(out.logical, from.logical);
    copy(out.name_offset, from.name_offset);
    copy(out.files, from.files);
    copy(out.dirs, from.dirs);
    copy(out.created, from.created);
    copy(out.modified, from.modified);
    copy(out.kind, from.kind);
    begin = end;
  }
  for (const std::uint32_t index : changed) {
    const Adjustment& part = deltas.at(order[index]);
    out.allocated[index] = part.allocated_after(out.allocated[index]);
    out.logical[index] = saturating_add(out.logical[index] - part.logical, part.gained_logical);
    out.files[index] -= part.files;
    out.dirs[index] -= part.dirs;
  }
  Tree next_tree(std::move(columns), tree.names_, tree.folders_, tree.links_);
  if (links) next_tree.prune_links(std::move(links->kept), std::move(links->gone), changed);
  return Pruned{.tree = std::move(next_tree),
                .parent = parent,
                .old_of_new = std::move(order),
                .split_hard_links = links && links->split};
}

void normalize_kept(const Tree& tree, NodeRef node, std::vector<NodeRef>& kept) {
  if (kept.empty()) return;
  // Index all candidates before walking parents: a kept folder can follow its children.
  std::unordered_set<std::uint32_t> selected;
  selected.reserve(kept.size());
  std::size_t count = 0;
  for (const NodeRef item : kept) {
    if (item != node && tree.contains(item) && selected.insert(item.value()).second)
      kept[count++] = item;
  }
  kept.resize(count);
  std::erase_if(kept, [&](NodeRef item) {
    for (NodeRef up = tree.parent(item); up != kNoNode; up = tree.parent(up)) {
      if (up == node) return false;
      if (selected.contains(up.value())) return true;
    }
    return true;  // Outside the cut.
  });
}

CutSize removed_by(const Tree& tree, const Cut& cut, std::optional<CutFolder> report) {
  if (cut.node == kRoot || !tree.contains(cut.node)) bad_cuts("a cut is the root or unknown");
  const auto entire = [&](NodeRef node, bool check_links) {
    return CutSize{.allocated = tree.allocated(node),
                   .logical = tree.logical(node),
                   .files = tree.files(node),
                   .hard_links = check_links && tree.has_hard_links(node)};
  };
  if (cut.kept.empty()) return entire(cut.node, true);
  const auto add = [](CutSize& to, const CutSize& from) {
    to.allocated = saturating_add(to.allocated, from.allocated);
    to.logical = saturating_add(to.logical, from.logical);
    to.files += from.files;
    to.hard_links |= from.hard_links;
  };
  KeptPaths paths(tree, cut);
  for (auto it = paths.order.rbegin(); it != paths.order.rend(); ++it) {
    const NodeRef folder = *it;
    CutSize& size = paths.folders.at(folder.value());
    const bool linked = tree.has_hard_links(folder);
    paths.removed_children(
        tree, folder, [&](NodeRef child) { add(size, entire(child, linked && !size.hard_links)); });
    if (folder == cut.node) break;
    if (report) (*report)(folder, size);
    add(paths.folders.at(tree.parent(folder).value()), size);
  }
  return paths.folders.at(cut.node.value());
}

Pruned without_subtree(const Tree& tree, NodeRef node, std::pmr::memory_resource* memory) {
  if (node == kRoot || !tree.contains(node)) {
    throw std::invalid_argument("without_subtree needs a node of the tree other than the root");
  }
  const Cut cut{.node = node};
  return without_parts(tree, std::span(&cut, 1), memory);
}

}  // namespace maior::tree
