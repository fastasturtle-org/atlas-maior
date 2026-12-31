#include "query/node.h"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "util/path_root.h"

namespace maior::query {

using tree::NodeRef;
using tree::Tree;

std::optional<NodeInfo> node_info(const Tree& tree, NodeRef node) {
  if (!tree.contains(node)) return std::nullopt;
  NodeInfo info{
      .node = node,
      .name = tree.name(node),
      .path = tree.path(node),
      .kind = tree.kind(node),
      .allocated = tree.allocated(node),
      .logical = tree.logical(node),
      .files = tree.files(node),
      .dirs = tree.dirs(node),
      .created = tree.created(node),
      .modified = tree.modified(node),
  };
  for (const NodeRef ancestor : tree.ancestors(node)) {
    info.ancestors.push_back({.node = ancestor, .name = tree.name(ancestor)});
  }
  return info;
}

std::optional<ChildrenPage> children_page(const Tree& tree, NodeRef node, std::size_t offset,
                                          std::size_t limit, Metric metric) {
  if (!tree.contains(node)) return std::nullopt;
  const tree::ChildRange all = tree.children(node);
  ChildrenPage page{.total = all.size(), .offset = offset};
  if (metric == Metric::allocated) {
    const tree::ChildRange slice = all.slice(offset, limit);
    page.items.assign(slice.begin(), slice.end());
    return page;
  }
  std::vector<NodeRef> sorted(all.begin(), all.end());
  std::ranges::stable_sort(sorted, std::greater<>(),
                           [&](NodeRef child) { return metric_value(tree, child, metric); });
  const std::size_t first = std::min(offset, sorted.size());
  const std::size_t last = first + std::min(limit, sorted.size() - first);
  page.items.assign(sorted.begin() + static_cast<std::ptrdiff_t>(first),
                    sorted.begin() + static_cast<std::ptrdiff_t>(last));
  return page;
}

namespace {

// The root and the parts of an absolute path, as lexically_normal gives them: no empty part, no
// ".", and ".." takes away the part before it (at the root it stays at the root). Plain text, not
// std::filesystem: on Windows that converts the name and throws for bytes that are not UTF-8.
struct NormalPath {
  std::string_view root;  // "/", or a drive "C:/" on Windows
  std::vector<std::string_view> parts;
};

std::optional<NormalPath> normal_path(std::string_view path) {
  const std::size_t root = root_size(path);
  if (root == 0) return std::nullopt;
  NormalPath normal{.root = path.substr(0, root)};
#if defined(_WIN32)
  constexpr std::string_view kSeparators = "/\\";
#else
  constexpr std::string_view kSeparators = "/";
#endif
  for (std::size_t start = root; start <= path.size();) {
    const std::size_t end = std::min(path.find_first_of(kSeparators, start), path.size());
    const std::string_view part = path.substr(start, end - start);
    if (part == "..") {
      if (!normal.parts.empty()) normal.parts.pop_back();
    } else if (!part.empty() && part != ".") {
      normal.parts.push_back(part);
    }
    start = end + 1;
  }
  return normal;
}

bool same_root(std::string_view a, std::string_view b) {
  // A drive letter in either case.
  const auto upper = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; };
  return std::ranges::equal(a, b, {}, upper, upper);
}

}  // namespace

std::optional<std::vector<std::string_view>> parts_below(std::string_view root,
                                                         std::string_view path) {
  auto wanted = normal_path(path);
  const auto top = normal_path(root);
  if (!wanted || !top || !same_root(wanted->root, top->root)) return std::nullopt;
  if (wanted->parts.size() < top->parts.size() ||
      !std::ranges::equal(top->parts, std::span(wanted->parts).first(top->parts.size()))) {
    return std::nullopt;
  }
  wanted->parts.erase(wanted->parts.begin(),
                      wanted->parts.begin() + static_cast<std::ptrdiff_t>(top->parts.size()));
  return std::move(wanted->parts);
}

std::optional<NodeRef> resolve(const Tree& tree, std::string_view path) {
  if (tree.empty()) return std::nullopt;
  const auto parts = parts_below(tree.name(tree::kRoot), path);
  if (!parts) return std::nullopt;
  NodeRef current = tree::kRoot;
  for (const std::string_view part : *parts) {
    const tree::ChildRange children = tree.children(current);
    const auto found =
        std::ranges::find(children, part, [&tree](NodeRef child) { return tree.name(child); });
    if (found == children.end()) return std::nullopt;
    current = *found;
  }
  return current;
}

std::vector<NodeRef> resolve_many(const Tree& tree, std::span<const std::string_view> paths) {
  if (paths.size() == 1) return {resolve(tree, paths.front()).value_or(tree::kNoNode)};
  std::vector<NodeRef> nodes(paths.size(), tree::kNoNode);
  if (tree.empty()) return nodes;
  std::vector<std::vector<std::string_view>> parts(paths.size());
  std::vector<std::size_t> pending;
  for (std::size_t i = 0; i < paths.size(); ++i) {
    auto below = parts_below(tree.name(tree::kRoot), paths[i]);
    if (!below) continue;
    nodes[i] = tree::kRoot;
    if (below->empty()) continue;
    parts[i] = std::move(*below);
    pending.push_back(i);
  }
  for (std::size_t depth = 0; !pending.empty(); ++depth) {
    std::map<NodeRef, std::unordered_map<std::string_view, NodeRef>> groups;
    for (const auto i : pending) groups[nodes[i]].try_emplace(parts[i][depth]);
    for (auto& [parent, names] : groups) {
      auto missing = names.size();
      for (const auto child : tree.children(parent)) {
        const auto match = names.find(tree.name(child));
        if (match == names.end() || match->second != tree::kNoNode) continue;
        match->second = child;
        if (--missing == 0) break;
      }
    }
    std::erase_if(pending, [&](std::size_t i) {
      nodes[i] = groups.at(nodes[i]).at(parts[i][depth]);
      return nodes[i] == tree::kNoNode || parts[i].size() == depth + 1;
    });
  }
  return nodes;
}

}  // namespace maior::query
