#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "layout/candidates.h"
#include "layout/queries.h"
#include "rules/rule_set.h"

namespace maior::layout {

template <class... Layouts>
struct TypeList {};

// Every candidate, in the order of the report.
using AllCandidates =
    TypeList<Baseline, AllocatedUnits, Sizes32, SizesDerived, TimesSame, TimesRuns, TimesVarint,
             NamesFront, NamesDedup, NamesDict, NamesDictFront, DirsSplit, HotCold, Compact,
             CompactDict, CompactDedup>;

// fn.template operator()<L>() for each layout of the list.
template <class... Layouts, class F>
void for_each_layout(TypeList<Layouts...> /*list*/, F&& fn) {
  (fn.template operator()<Layouts>(), ...);
}

// What the reads ask for, picked once from the product tree by seed.
struct Picks {
  std::vector<NodeRef> folders;      // 10 000, repeats when the tree has fewer
  std::vector<NodeRef> map_folders;  // 100
  std::vector<NodeRef> nodes;        // 100 000
  std::vector<std::string> paths;    // of 10 000 nodes
  std::vector<std::string> queries;
  UnixTime age_reference = 0;
  std::shared_ptr<const rules::RuleSet> rules;
};

[[nodiscard]] Picks make_picks(const tree::Tree& tree, std::uint32_t seed, UnixTime age_reference);

struct Read {
  std::string name;
  std::function<std::uint64_t()> run;  // the result must be the same for every layout
};

struct Built {
  std::string name;
  FieldBytes bytes;
  std::vector<Read> reads;
};

inline std::uint64_t map_sum(const query::TreemapResult& map) {
  std::uint64_t sum = map.rects.size() * 1'000'003 + map.labels.size();
  for (const query::MapRect& rect : map.rects) {
    sum += rect.node.value() + static_cast<std::uint64_t>(rect.color + 2) * 7 +
           static_cast<std::uint64_t>(rect.age + 2) * 11;
  }
  return sum;
}

inline query::TreemapRequest map_request(UnixTime age_reference) {
  return {.width = 1600,
          .height = 1000,
          .min_px = 3,
          .max_rects = 50'000,
          .collapse = true,
          .label_size = query::LabelSize{.width = 40, .height = 14},
          .age_reference = age_reference};
}

// The layout and the reads on it; the reads keep it alive.
template <Layout L>
Built make_built(std::shared_ptr<const L> layout, const Picks& picks) {
  Built built{.name = std::string(L::kName), .bytes = layout->bytes()};
  const auto add = [&](std::string name, std::function<std::uint64_t()> run) {
    built.reads.push_back({std::move(name), std::move(run)});
  };
  add("walk", [layout] { return walk_depth_first(*layout); });
  add("subtree sums x101", [layout, &picks] {
    std::uint64_t sum = subtree_sum(*layout, tree::kRoot);
    for (const NodeRef folder : picks.map_folders) sum += subtree_sum(*layout, folder);
    return sum;
  });
  add("children x10k", [layout, &picks] { return list_children(*layout, picks.folders); });
  add("paths x100k", [layout, &picks] { return path_lengths(*layout, picks.nodes); });
  add("resolve x10k", [layout, &picks] {
    std::uint64_t sum = 0;
    for (const std::string& text : picks.paths)
      sum += resolve(*layout, text).value_or(tree::kNoNode).value();
    return sum;
  });
  add("treemap root", [layout, &picks] {
    return map_sum(treemap(*layout, tree::kRoot, map_request(picks.age_reference)));
  });
  add("treemap x100", [layout, &picks] {
    std::uint64_t sum = 0;
    for (const NodeRef folder : picks.map_folders) {
      sum += map_sum(treemap(*layout, folder, map_request(picks.age_reference)));
    }
    return sum;
  });
  add("search x4", [layout, &picks] {
    std::uint64_t sum = 0;
    for (const std::string& words : picks.queries) {
      const query::SearchResult result = search(*layout, query::SearchQuery(words));
      sum += result.total;
      for (const NodeRef item : result.items) sum += item.value();
    }
    return sum;
  });
  add("rule names", [layout, &picks] { return rule_name_pass(*layout, *picks.rules); });
  add("age breakdown", [layout, &picks] {
    std::uint64_t sum = 0;
    for (const query::GroupTotals& totals :
         age_breakdown(*layout, tree::kRoot, picks.age_reference)) {
      sum += totals.allocated + totals.logical + totals.files;
    }
    return sum;
  });
  add("type breakdown", [layout] {
    const std::vector<std::int8_t> groups = file_groups(*layout);
    std::uint64_t sum = 0;
    for (const query::GroupTotals& totals : breakdown(*layout, tree::kRoot, groups)) {
      sum += totals.allocated + totals.logical + totals.files;
    }
    return sum;
  });
  return built;
}

}  // namespace maior::layout
