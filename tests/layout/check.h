#pragma once

// What every candidate must give: each field of each node as in the product tree, and the same
// answers to the product queries. A check returns the differences it found, at most kMaxReported;
// empty means equal.

#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "layout/layout.h"
#include "layout/queries.h"

namespace maior::layout {

inline constexpr std::size_t kMaxReported = 20;

class Differences {
 public:
  template <class... Args>
  void add(std::format_string<Args...> format, Args&&... args) {
    ++count_;
    if (lines_.size() < kMaxReported)
      lines_.push_back(std::format(format, std::forward<Args>(args)...));
  }
  [[nodiscard]] bool empty() const { return count_ == 0; }
  [[nodiscard]] std::size_t count() const { return count_; }
  [[nodiscard]] std::string text() const {
    std::string out = std::format("{} differences\n", count_);
    for (const std::string& line : lines_) out += line + "\n";
    return out;
  }

 private:
  std::size_t count_ = 0;
  std::vector<std::string> lines_;
};

inline std::string show(std::optional<UnixTime> time) {
  return time ? std::to_string(*time) : "none";
}

inline std::string show(ChildRange range) {
  return std::format("[{}, {})", (*range.begin()).value(), (*range.end()).value());
}

// Every field of every node; the path of up to `paths` nodes (all when the tree is smaller).
template <Layout L>
Differences compare_nodes(const L& layout, const tree::Tree& tree, std::size_t paths = 2000) {
  Differences found;
  if (layout.size() != tree.size()) {
    found.add("size {} != {}", layout.size(), tree.size());
    return found;
  }
  NameScratch scratch;
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const NodeRef node(i);
    if (layout.kind(node) != tree.kind(node)) found.add("node {}: kind", i);
    if (layout.allocated(node) != tree.allocated(node)) {
      found.add("node {}: allocated {} != {}", i, layout.allocated(node), tree.allocated(node));
    }
    if (layout.logical(node) != tree.logical(node)) {
      found.add("node {}: logical {} != {}", i, layout.logical(node), tree.logical(node));
    }
    if (layout.files(node) != tree.files(node)) found.add("node {}: files", i);
    if (layout.dirs(node) != tree.dirs(node)) found.add("node {}: dirs", i);
    if (layout.created(node) != tree.created(node)) {
      found.add("node {}: created {} != {}", i, show(layout.created(node)),
                show(tree.created(node)));
    }
    if (layout.modified(node) != tree.modified(node)) {
      found.add("node {}: modified {} != {}", i, show(layout.modified(node)),
                show(tree.modified(node)));
    }
    const ChildRange children = layout.children(node);
    const ChildRange expected = tree.children(node);
    if (*children.begin() != *expected.begin() || children.size() != expected.size()) {
      found.add("node {}: children {} != {}", i, show(children), show(expected));
    }
    const ChildRange next = layout.next_level(children);
    if (!(next.empty() && tree.next_level(expected).empty()) &&
        (*next.begin() != *tree.next_level(expected).begin() ||
         next.size() != tree.next_level(expected).size())) {
      found.add("node {}: next level {} != {}", i, show(next), show(tree.next_level(expected)));
    }
    if (layout.parent(node) != tree.parent(node)) {
      found.add("node {}: parent {} != {}", i, layout.parent(node).value(),
                tree.parent(node).value());
    }
    if (layout.name(node, scratch) != tree.name(node)) found.add("node {}: name", i);
  }
  // Names again in a random order: a coder that goes on from the name before must not rely on
  // being asked in order.
  std::mt19937 random(static_cast<std::uint32_t>(tree.size()));
  for (std::size_t k = 0; k < std::min<std::size_t>(tree.size(), 5000); ++k) {
    const NodeRef node(static_cast<std::uint32_t>(random() % tree.size()));
    if (layout.name(node, scratch) != tree.name(node))
      found.add("node {}: name, random", node.value());
  }
  const std::size_t step = std::max<std::size_t>(1, tree.size() / std::max<std::size_t>(paths, 1));
  for (std::size_t i = 0; i < tree.size(); i += step) {
    const NodeRef node(static_cast<std::uint32_t>(i));
    if (path(layout, node) != tree.path(node)) found.add("node {}: path", i);
  }
  return found;
}

inline void compare_maps(Differences& found, std::string_view what, const query::TreemapResult& a,
                         const query::TreemapResult& b) {
  if (a.rects.size() != b.rects.size() || a.labels != b.labels || a.truncated != b.truncated ||
      a.chains.size() != b.chains.size()) {
    found.add("{}: {} rects, {} labels, {} chains != {}, {}, {}", what, a.rects.size(),
              a.labels.size(), a.chains.size(), b.rects.size(), b.labels.size(), b.chains.size());
    return;
  }
  for (std::size_t i = 0; i < a.rects.size(); ++i) {
    const query::MapRect& x = a.rects[i];
    const query::MapRect& y = b.rects[i];
    if (x.node != y.node || x.parent != y.parent || x.depth != y.depth || x.kind != y.kind ||
        x.color != y.color || x.age != y.age || !(x.box == y.box)) {
      found.add("{}: rect {} differs (node {} != {})", what, i, x.node.value(), y.node.value());
      return;
    }
  }
  for (std::size_t i = 0; i < a.chains.size(); ++i) {
    if (a.chains[i].top != b.chains[i].top || a.chains[i].members != b.chains[i].members) {
      found.add("{}: chain {} differs", what, i);
      return;
    }
  }
}

inline bool same_totals(const query::GroupTotals& a, const query::GroupTotals& b) {
  return a.allocated == b.allocated && a.logical == b.logical && a.files == b.files;
}

// Search words from the names of the tree: whole names, parts, two words, other case.
inline std::vector<std::string> search_words(const tree::Tree& tree, std::mt19937& random,
                                             std::size_t count) {
  std::vector<std::string> words{"a", "node_modules", "отчёт", "JS", "zzz-no-such-name"};
  for (std::size_t k = 0; k < count && tree.size() > 1; ++k) {
    const std::string name(
        tree.name(NodeRef(1 + static_cast<std::uint32_t>(random() % (tree.size() - 1)))));
    if (name.empty()) continue;
    const std::size_t from = random() % name.size();
    const std::size_t length = 1 + random() % std::min<std::size_t>(6, name.size() - from);
    switch (k % 4) {
      case 0:
        words.push_back(name);
        break;
      case 1:
        words.push_back(name.substr(from, length));
        break;
      case 2:
        words.push_back(name.substr(0, length) + " " + name.substr(from, 1));
        break;
      default:
        std::string upper = name.substr(from, length);
        for (char& c : upper) {
          if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        words.push_back(upper);
    }
  }
  return words;
}

// The product queries on the root and on `folders` random directories, by seed.
template <Layout L>
Differences compare_queries(const L& layout, const tree::Tree& tree, std::uint32_t seed,
                            std::size_t folders = 20, UnixTime age_reference = 1'800'000'000) {
  Differences found;
  if (tree.empty()) {
    if (layout.size() != 0) found.add("not empty");
    return found;
  }
  std::mt19937 random(seed);
  std::vector<NodeRef> dirs;
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    if (tree.is_dir(NodeRef(i))) dirs.push_back(NodeRef(i));
  }
  std::vector<NodeRef> places{tree::kRoot};
  for (std::size_t k = 0; k < folders && !dirs.empty(); ++k)
    places.push_back(dirs[random() % dirs.size()]);
  places.push_back(NodeRef(static_cast<std::uint32_t>(random() % tree.size())));  // a file, maybe

  const std::vector<query::TreemapRequest> requests{
      {.width = 1600,
       .height = 1000,
       .collapse = true,
       .label_size = query::LabelSize{.width = 40, .height = 14},
       .age_reference = age_reference},
      {.width = 900,
       .height = 700,
       .min_px = 1,
       .max_rects = 3000,
       .metric = query::Metric::logical,
       .age_reference = age_reference},
      {.width = 300,
       .height = 200,
       .min_px = 3,
       .metric = query::Metric::files,
       .collapse = true,
       .age_reference = age_reference},
  };
  for (const NodeRef place : places) {
    for (std::size_t r = 0; r < requests.size(); ++r) {
      compare_maps(found, std::format("treemap {} of node {}", r, place.value()),
                   treemap(layout, place, requests[r]), query::treemap(tree, place, requests[r]));
    }
    for (const query::Metric metric :
         {query::Metric::allocated, query::Metric::logical, query::Metric::files}) {
      for (const auto& [offset, limit] : {std::pair<std::size_t, std::size_t>{0, 10}, {3, 5}}) {
        const auto page = children_page(layout, place, offset, limit, metric);
        const auto expected = query::children_page(tree, place, offset, limit, metric);
        if (page->total != expected->total || page->items != expected->items) {
          found.add("children of node {} by metric {}", place.value(), static_cast<int>(metric));
        }
      }
    }
    const query::AgeBreakdown ages = age_breakdown(layout, place, age_reference);
    const query::AgeBreakdown expected_ages = query::age_breakdown(tree, place, age_reference);
    for (std::size_t k = 0; k < ages.size(); ++k) {
      if (!same_totals(ages[k], expected_ages[k]))
        found.add("age breakdown of node {}", place.value());
    }
  }

  const std::vector<std::int8_t> groups = file_groups(layout);
  if (groups != query::file_groups(tree)) found.add("file groups");
  for (const NodeRef place : places) {
    const query::Breakdown sums = breakdown(layout, place, groups);
    const query::Breakdown expected = query::breakdown(tree, place, groups);
    for (std::size_t k = 0; k < sums.size(); ++k) {
      if (!same_totals(sums[k], expected[k])) found.add("type breakdown of node {}", place.value());
    }
  }

  for (const std::string& words : search_words(tree, random, 40)) {
    const query::SearchQuery query(words);
    const NodeRef under = places[random() % places.size()];
    const query::SearchResult result = search(layout, query, 50, under);
    const query::SearchResult expected =
        query::search(tree, query, {.limit = 50, .under = under, .threads = 1});
    if (result.total != expected.total || result.items != expected.items) {
      found.add("search '{}' under {}: {} hits != {}", words, under.value(), result.total,
                expected.total);
    }
  }

  for (std::size_t k = 0; k < 200; ++k) {
    const NodeRef node(static_cast<std::uint32_t>(random() % tree.size()));
    const std::string text = tree.path(node);
    if (resolve(layout, text) != query::resolve(tree, text))
      found.add("resolve of node {}", node.value());
  }
  return found;
}

}  // namespace maior::layout
