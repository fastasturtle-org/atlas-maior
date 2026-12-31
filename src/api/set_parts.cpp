#include "api/set_parts.h"

#include <unordered_set>
#include <utility>

#include "query/node.h"

namespace maior::api {

using tree::NodeRef;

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
    // The set can come from a different scan with a narrower scope.
    if (scan.pauses_mark(member)) continue;
    const NodeRef node = node_of(member.node, member.path);
    if (node == tree::kNoNode || node == tree::kRoot || !tree.contains(node)) continue;
    if (!same && tree.is_dir(node) != member.dir) continue;
    if (!seen.insert(node.value()).second) continue;
    tree::Cut cut{.node = node};
    cut.kept.reserve(member.kept.size());
    for (const SetKept& kept : member.kept) cut.kept.push_back(node_of(kept.node, kept.path));
    tree::normalize_kept(tree, node, cut.kept);
    cuts.push_back(std::move(cut));
  }
  return cuts;
}

}  // namespace maior::api
