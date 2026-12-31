#include "api/set_parts.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "query/node.h"

namespace maior::api {
namespace {

using tree::NodeRef;

bool at_or_below(const tree::Tree& tree, NodeRef node, NodeRef top) {
  for (NodeRef up = node; up != tree::kNoNode; up = tree.parent(up)) {
    if (up == top) return true;
  }
  return false;
}

}  // namespace

std::vector<tree::Cut> set_cuts(const SetView& view, const ReadyScan& scan) {
  const tree::Tree& tree = *scan.tree;
  const bool same = view.scan_id == scan.id;
  const auto node_of = [&](NodeRef node, const std::string& path) {
    return same ? node : query::resolve(tree, path).value_or(tree::kNoNode);
  };
  std::vector<tree::Cut> cuts;
  std::unordered_set<std::uint32_t> seen;
  for (const SetMember& member : view.members) {
    if (member.node == tree::kNoNode) continue;  // A paused or missing mark is never active.
    const NodeRef node = node_of(member.node, member.path);
    if (node == tree::kNoNode || node == tree::kRoot || !tree.contains(node)) continue;
    if (!same && tree.is_dir(node) != member.dir) continue;
    if (!seen.insert(node.value()).second) continue;
    tree::Cut cut{.node = node};
    for (const SetKept& kept : member.kept) {
      const NodeRef inside = node_of(kept.node, kept.path);
      if (inside == tree::kNoNode || inside == node || !tree.contains(inside)) continue;
      if (!at_or_below(tree, inside, node) || std::ranges::contains(cut.kept, inside)) continue;
      cut.kept.push_back(inside);
    }
    // A kept item inside another one counts with it.
    std::erase_if(cut.kept, [&](NodeRef k) {
      return std::ranges::any_of(
          cut.kept, [&](NodeRef other) { return other != k && at_or_below(tree, k, other); });
    });
    cuts.push_back(std::move(cut));
  }
  return cuts;
}

}  // namespace maior::api
