#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tree/tree.h"
#include "util/unix_time.h"

namespace maior::layout {

using tree::ChildRange;
using tree::NodeKind;
using tree::NodeRef;

// Bytes of a candidate by field group, counted from the capacity of its arrays.
struct FieldBytes {
  std::size_t structure = 0;  // children, parent, kind
  std::size_t allocated = 0;
  std::size_t logical = 0;
  std::size_t counts = 0;  // files and dirs of the subtree
  std::size_t times = 0;
  std::size_t names = 0;
  std::size_t padding = 0;

  [[nodiscard]] std::size_t total() const {
    return structure + allocated + logical + counts + times + names + padding;
  }
};

// Where name() may decode a name; one for each layout. A layout that codes a name against the
// one before goes on from the entry it decoded last when the next call asks for the one after.
struct NameScratch {
  std::string text;
  std::uint32_t node = tree::kNoNode.value();
  std::size_t offset = 0;
};

// A tree layout under test. It is made from the finished product tree and keeps its node ids:
// breadth-first, the children of a node one id range, largest first. The view that name()
// returns lives until the next call with the same scratch.
template <class L>
concept Layout = std::constructible_from<L, const tree::Tree&> &&
                 requires(const L& layout, NodeRef node, ChildRange range, NameScratch& scratch) {
                   { L::kName } -> std::convertible_to<std::string_view>;
                   { layout.size() } -> std::same_as<std::size_t>;
                   { layout.kind(node) } -> std::same_as<NodeKind>;
                   { layout.allocated(node) } -> std::same_as<std::uint64_t>;
                   { layout.logical(node) } -> std::same_as<std::uint64_t>;
                   { layout.files(node) } -> std::same_as<std::uint64_t>;
                   { layout.dirs(node) } -> std::same_as<std::uint64_t>;
                   { layout.created(node) } -> std::same_as<std::optional<UnixTime>>;
                   { layout.modified(node) } -> std::same_as<std::optional<UnixTime>>;
                   { layout.children(node) } -> std::same_as<ChildRange>;
                   { layout.next_level(range) } -> std::same_as<ChildRange>;
                   { layout.parent(node) } -> std::same_as<NodeRef>;
                   { layout.name(node, scratch) } -> std::same_as<std::string_view>;
                   { layout.bytes() } -> std::same_as<FieldBytes>;
                 };

// A layout that keeps each distinct name once can answer a name question once per name.
// for_each_name calls fn(id, name) for ids 0, 1, ... in order.
template <class L>
concept NameDictionary = Layout<L> && requires(const L& layout, NodeRef node,
                                               void (*fn)(std::uint32_t, std::string_view)) {
  { layout.name_id(node) } -> std::same_as<std::uint32_t>;
  { layout.name_count() } -> std::same_as<std::size_t>;
  layout.for_each_name(fn);
};

template <Layout L>
bool is_dir(const L& layout, NodeRef node) {
  return layout.kind(node) == NodeKind::dir;
}

template <Layout L>
bool contains(const L& layout, NodeRef node) {
  return node.value() < layout.size();
}

template <Layout L>
std::vector<NodeRef> ancestors(const L& layout, NodeRef node) {
  std::vector<NodeRef> chain;
  for (NodeRef at = layout.parent(node); at != tree::kNoNode; at = layout.parent(at)) {
    chain.push_back(at);
  }
  std::ranges::reverse(chain);
  return chain;
}

// As tree::Tree::path.
template <Layout L>
std::string path(const L& layout, NodeRef node) {
  std::string text;
  NameScratch scratch;
  for (const NodeRef part : ancestors(layout, node)) {
    text += layout.name(part, scratch);
    if (!text.ends_with('/')) text += '/';
  }
  text += layout.name(node, scratch);
  return text;
}

template <class T>
std::size_t capacity_bytes(const std::vector<T>& values) {
  return values.capacity() * sizeof(T);
}

}  // namespace maior::layout
