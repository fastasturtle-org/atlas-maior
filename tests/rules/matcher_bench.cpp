#include <malloc/malloc.h>

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <new>
#include <random>

#include "api/rules_body.h"
#include "api/tree_body.h"
#include "layout/tree_dump.h"
#include "query/treemap.h"
#include "rules/entities.h"
#include "rules/matcher.h"
#include "rules/rule_trees.h"
#include "rules/scope.h"
#include "scan/scan.h"
#include "server/system.h"
#include "support/synthetic_tree.h"
#include "tree/builder.h"

namespace {

std::atomic<std::size_t> g_live{0};
std::atomic<std::size_t> g_peak{0};

void* counted(std::size_t size) {
  void* block = std::malloc(size == 0 ? 1 : size);
  if (block == nullptr) throw std::bad_alloc();
  const std::size_t live = g_live += malloc_size(block);
  std::size_t peak = g_peak.load();
  while (live > peak && !g_peak.compare_exchange_weak(peak, live)) {
  }
  return block;
}

void released(void* block) {
  if (block == nullptr) return;
  g_live -= malloc_size(block);
  std::free(block);
}

}  // namespace

void* operator new(std::size_t size) { return counted(size); }
void* operator new[](std::size_t size) { return counted(size); }
void operator delete(void* block) noexcept { released(block); }
void operator delete[](void* block) noexcept { released(block); }
void operator delete(void* block, std::size_t) noexcept { released(block); }
void operator delete[](void* block, std::size_t) noexcept { released(block); }

namespace maior::rules {
namespace {

using tree::NodeRef;

// Projects of a developer: source folders, packages, repositories and build folders.
tree::Tree project_tree(std::uint32_t nodes) {
  std::mt19937 random(7);
  tree::TreeBuilder builder("/Users/me/work");
  builder.reserve(nodes, nodes * 14);
  std::uint32_t made = 1;
  std::vector<NodeRef> dirs{tree::kRoot};
  const auto add_dir = [&](NodeRef parent, std::string_view name) {
    ++made;
    const NodeRef dir = builder.add_dir(parent, name, 4096);
    dirs.push_back(dir);
    return dir;
  };
  while (made < nodes) {
    const NodeRef parent = dirs[random() % dirs.size()];
    switch (random() % 40) {
      case 0: {
        const NodeRef project = add_dir(parent, std::format("p{}", made));
        builder.add_file(project, "package.json", 4096, 900);
        add_dir(project, "node_modules");
        add_dir(project, ".git");
        made += 1;
        break;
      }
      case 1:
        builder.add_file(parent, ".DS_Store", 8192, 6148);
        ++made;
        break;
      case 2: {
        const NodeRef build = add_dir(parent, "build");
        builder.add_file(build, "CMakeCache.txt", 40960, 40000);
        ++made;
        break;
      }
      case 3:
        add_dir(parent, "__pycache__");
        break;
      default:
        if (random() % 5 == 0) {
          add_dir(parent, std::format("dir{}", random() % 5000));
        } else {
          builder.add_file(parent, std::format("File{}.java", random() % 100000), random() % 50000,
                           1000);
          ++made;
        }
    }
  }
  return std::move(builder).build();
}

void measure(const tree::Tree& tree, const std::shared_ptr<const RuleSet>& set,
             std::string_view what) {
  std::vector<double> times;
  std::size_t peak = 0;
  std::shared_ptr<const Index> index;
  for (int run = 0; run < 5; ++run) {
    index.reset();
    const std::size_t before = g_live.load();
    g_peak = before;
    const auto start = std::chrono::steady_clock::now();
    index = match(tree, set);
    times.push_back(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count());
    peak = std::max(peak, g_peak.load() - before);
  }
  std::ranges::sort(times);
  const double nodes = static_cast<double>(tree.size());
  std::printf(
      "%.*s: %zu nodes, %zu matches, %zu places; median %.1f ms (min %.1f, max %.1f); "
      "kept %.2f bytes/node, peak while matching %.2f bytes/node\n",
      static_cast<int>(what.size()), what.data(), tree.size(), index->matches().size(),
      index->places().size(), times[2], times[0], times[4],
      static_cast<double>(index->memory_bytes()) / nodes, static_cast<double>(peak) / nodes);
}

// Run by hand: rules_tests "[.bench]"
TEST_CASE("matching 6 M nodes with the built-in rules", "[.bench]") {
  const tree::Tree tree = project_tree(6'000'000);
  measure(tree, test::builtin_rules("/Users/me"), "made-up projects");
}

double median_ms(const std::function<void()>& work) {
  std::vector<double> times;
  for (int run = 0; run < 7; ++run) {
    const auto start = std::chrono::steady_clock::now();
    work();
    times.push_back(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count());
  }
  std::ranges::sort(times);
  return times[3];
}

// Run by hand: rules_bench "[.folder]". Count groups, rules and matched places in a folder.
void measure_folders(std::shared_ptr<const tree::Tree> tree) {
  const auto set = test::builtin_rules("/Users/me");
  api::RulesState state;
  state.rules = set;
  state.index = match(*tree, set);
  state.index_scan = 1;
  const api::ReadyScan scan{.id = 1, .tree = tree};
  const Index& index = *state.index;
  std::printf("%zu nodes, %zu matches, %zu places\n", tree->size(), index.matches().size(),
              index.places().size());

  // The root, the top folder with the most places, and folders on the way down to a deep place.
  std::vector<NodeRef> folders{tree::kRoot};
  NodeRef best = tree::kRoot;
  std::size_t most = 0;
  for (const NodeRef child : tree->children(tree::kRoot)) {
    const Subtree inside(*tree, child);
    const auto count = std::ranges::count_if(
        index.places(), [&](const Match& m) { return inside.contains(NodeRef(m.node)); });
    if (static_cast<std::size_t>(count) > most) {
      most = static_cast<std::size_t>(count);
      best = child;
    }
  }
  folders.push_back(best);
  const std::vector<NodeRef> chain = tree->ancestors(NodeRef(index.places().back().node));
  for (std::size_t i = 2; i < chain.size(); i += 2) folders.push_back(chain[i]);

  for (const NodeRef folder : folders) {
    const Subtree inside(*tree, folder);
    std::size_t places = 0;
    for (const Match& m : index.places()) places += inside.contains(NodeRef(m.node)) ? 1 : 0;
    std::size_t bytes = 0;
    const double listing =
        median_ms([&] { bytes += api::rules_body(state, &scan, folder).size(); });
    const double subtree = median_ms([&] { bytes += Subtree(*tree, folder).runs().size(); });
    const double counts = median_ms([&] { bytes += counts_in(index, *tree, inside).size(); });
    std::printf(
        "  %-60s %8u files %7zu places: listing %.2f ms (subtree %.3f ms, rule counts %.2f ms)\n",
        tree->path(folder).c_str(), static_cast<unsigned>(tree->files(folder)), places, listing,
        subtree, counts);
    CHECK(bytes > 0);
  }
}

TEST_CASE("the rules listing of a folder of a 5 M node home folder", "[.folder]") {
  measure_folders(std::make_shared<const tree::Tree>(test::synthetic_tree(
      {.seed = 3, .nodes = 5'000'000, .root = "/Users/me", .projects = true})));
}

TEST_CASE("the rules listing of a folder of 6 M nodes of projects", "[.folder]") {
  measure_folders(std::make_shared<const tree::Tree>(project_tree(6'000'000)));
}

std::string size_text(std::uint64_t bytes) {
  return std::format("{:.2f} GB", static_cast<double>(bytes) / 1e9);
}

// Run by hand: MAIOR_RULES_BENCH_ROOT=<folder> rules_bench "[.real]"; with
// MAIOR_RULES_BENCH_RULE=<rule id> it lists every match of that rule.
TEST_CASE("matching a real folder with the built-in rules", "[.real]") {
  const char* root = std::getenv("MAIOR_RULES_BENCH_ROOT");
  const char* home = std::getenv("HOME");
  REQUIRE(root != nullptr);
  REQUIRE(home != nullptr);
  ScanProgress progress;
  auto scanned = server::disk_scanner(std::nullopt)(root, progress, {});
  REQUIRE(scanned);
  const tree::Tree& tree = scanned->tree;
  const auto set = test::builtin_rules(home);
  measure(tree, set, root);

  const auto index = match(tree, set);
  std::map<std::string, std::size_t> totals;
  for (const Match& place : index->places()) ++totals[set->rule(place.rule).group->id];
  for (const auto& [group, count] : totals) {
    std::printf("  %-16s %6zu places\n", group.c_str(), count);
  }
  std::printf("  largest places:\n");
  for (std::size_t i = 0; i < std::min<std::size_t>(25, index->places().size()); ++i) {
    const Match& place = index->places()[i];
    std::printf("  %10s  %-34s %s\n", size_text(tree.allocated(NodeRef(place.node))).c_str(),
                set->rule(place.rule).id.c_str(), tree.path(NodeRef(place.node)).c_str());
  }
  std::map<std::string, std::pair<std::size_t, std::uint64_t>> by_rule;
  for (std::size_t i = 0; i < set->rules().size(); ++i) {
    const RuleCount& count = index->counts()[i];
    if (count.places > 0) by_rule[set->rule(i).id] = {count.places, count.allocated};
  }
  if (const char* only = std::getenv("MAIOR_RULES_BENCH_RULE")) {
    for (const Match& match : index->matches()) {
      if (set->rule(match.rule).id != only) continue;
      std::printf("  match %10s %s\n", size_text(tree.allocated(NodeRef(match.node))).c_str(),
                  tree.path(NodeRef(match.node)).c_str());
    }
  }
  std::printf("  all matches by rule:\n");
  for (const auto& [id, count] : by_rule) {
    std::printf("  %-40s %7zu %s\n", id.c_str(), count.first, size_text(count.second).c_str());
  }
}

double median_of(std::vector<double> times) {
  std::ranges::sort(times);
  const std::size_t n = times.size();
  return n % 2 == 1 ? times[n / 2] : (times[n / 2 - 1] + times[n / 2]) / 2;
}

double elapsed_ms(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
      .count();
}

// Run by hand: rules_bench "[.entity]". The matcher with and without the rule git-checkout, and
// the treemap of the root as the page asks it, with and without places=1; alternating rounds, so
// a busy machine slows both sides alike.
void measure_entities(const std::shared_ptr<const tree::Tree>& shared, std::string_view home,
                      std::string_view what) {
  const tree::Tree& tree = *shared;
  const auto with = test::builtin_rules(home);
  const auto without = test::builtin_rules(home, Settings{.off = {"developer-tools/git-checkout"}});
  std::vector<double> with_ms;
  std::vector<double> without_ms;
  std::shared_ptr<const Index> index;
  for (int round = 0; round < 5; ++round) {
    for (const bool checkout : {round % 2 == 0, round % 2 != 0}) {
      const auto start = std::chrono::steady_clock::now();
      auto made = match(tree, checkout ? with : without);
      (checkout ? with_ms : without_ms).push_back(elapsed_ms(start));
      if (checkout) index = std::move(made);
    }
  }
  const auto checkout_rule = with->find("developer-tools/git-checkout");
  REQUIRE(checkout_rule);
  REQUIRE(index != nullptr);
  const std::size_t checkouts = static_cast<std::size_t>(std::ranges::count_if(
      index->matches(), [&](const Match& m) { return m.rule == *checkout_rule; }));
  std::printf(
      "%.*s: %zu nodes, %zu matches, %zu checkouts\n  matcher: median %.1f ms with git-checkout, "
      "%.1f ms without (%+.1f %%)\n",
      static_cast<int>(what.size()), what.data(), tree.size(), index->matches().size(), checkouts,
      median_of(with_ms), median_of(without_ms),
      (median_of(with_ms) / median_of(without_ms) - 1) * 100);

  const api::ReadyScan scan{.id = 1, .tree = shared};
  const query::TreemapRequest map{.width = 1260,
                                  .height = 930,
                                  .min_px = 3,
                                  .max_rects = 50000,
                                  .collapse = true,
                                  .label_size = query::LabelSize{.width = 40, .height = 14}};
  std::vector<double> plain_ms;
  std::vector<double> places_ms;
  std::size_t plain_bytes = 0;
  std::size_t places_bytes = 0;
  std::size_t rects = 0;
  std::size_t places = 0;
  for (int round = 0; round < 8; ++round) {
    for (const bool with_places : {round % 2 == 0, round % 2 != 0}) {
      const auto start = std::chrono::steady_clock::now();
      const query::TreemapResult result = query::treemap(*shared, tree::kRoot, map);
      api::MapRules parts;
      if (with_places) {
        parts.stamp = api::RulesStamp{.ready = true, .revision = 1};
        parts.places = api::map_places(*index, result);
        places = parts.places->nodes.size();
      }
      const std::string body = api::treemap_body(scan, tree::kRoot, map, result, parts);
      (with_places ? places_ms : plain_ms).push_back(elapsed_ms(start));
      (with_places ? places_bytes : plain_bytes) = body.size();
      rects = result.rects.size();
    }
  }
  std::printf(
      "  treemap 1260 x 930: %zu rects, %zu places; median %.2f ms without places, %.2f ms with "
      "(%+.2f ms); body %zu → %zu bytes\n",
      rects, places, median_of(plain_ms), median_of(places_ms),
      median_of(places_ms) - median_of(plain_ms), plain_bytes, places_bytes);
}

TEST_CASE("entities: 6 M nodes of projects", "[.entity]") {
  measure_entities(std::make_shared<const tree::Tree>(project_tree(6'000'000)), "/Users/me",
                   "made-up projects");
}

TEST_CASE("entities: a 5 M node home folder", "[.entity]") {
  measure_entities(std::make_shared<const tree::Tree>(test::synthetic_tree(
                       {.seed = 3, .nodes = 5'000'000, .root = "/Users/me", .projects = true})),
                   "/Users/me", "made-up home folder");
}

// A home folder of about `nodes` nodes: the JetBrains folders of a monorepo developer (IDE
// versions with their indexes, 64 Bazel output bases, 64 accio indexes, settings) and projects.
tree::Tree named_tree(std::uint32_t nodes) {
  std::mt19937 random(11);
  tree::TreeBuilder builder("/Users/me");
  builder.reserve(nodes, nodes * 14);
  std::uint32_t made = 1;
  const auto dir = [&](NodeRef parent, std::string_view name) {
    ++made;
    return builder.add_dir(parent, name, 4096);
  };
  const auto files = [&](NodeRef parent, int count) {
    for (int i = 0; i < count; ++i, ++made) {
      builder.add_file(parent, std::format("f{}", i), 4096 * (1 + random() % 64), 1000);
    }
  };
  const NodeRef library = dir(tree::kRoot, "Library");
  const NodeRef caches = dir(dir(library, "Caches"), "JetBrains");
  const NodeRef support = dir(dir(library, "Application Support"), "JetBrains");
  const char* products[] = {"IntelliJIdea", "PyCharm", "GoLand", "WebStorm", "CLion", "Rider"};
  for (const char* product : products) {
    for (int minor = 1; minor <= 5; ++minor) {
      const std::string name = std::format("{}2026.{}", product, minor);
      const NodeRef system = dir(caches, name);
      for (const char* part : {"index", "caches", "LocalHistory", "acp-agents", "tmp"}) {
        files(dir(system, part), 2000);
      }
      files(dir(support, name), 200);
    }
  }
  const NodeRef bazel = dir(caches, "MonorepoBazel");
  const NodeRef accio = dir(dir(tree::kRoot, ".cache"), "accio");
  for (int i = 0; i < 64; ++i) {
    const NodeRef base = dir(bazel, std::format("{:032x}", 0x1234567u * (i + 1)));
    builder.add_file(base, "DO_NOT_BUILD_HERE", 4096, 40);
    files(dir(base, "execroot"), 3000);
    const NodeRef index = dir(accio, std::format("{:016x}", 0x7654321u * (i + 1)));
    builder.add_file(index, "meta.json", 4096 * 160, 665000);
    files(index, 300);
  }
  std::vector<NodeRef> dirs{dir(tree::kRoot, "work")};
  while (made < nodes) {
    const NodeRef parent = dirs[random() % dirs.size()];
    if (random() % 8 == 0) {
      dirs.push_back(dir(parent, std::format("d{}", made)));
    } else {
      builder.add_file(parent, std::format("f{}", made), 4096, 900);
      ++made;
    }
  }
  return std::move(builder).build();
}

// Run by hand: rules_bench "[.named]". The match, the naming of the named places after it (with
// probes that read from memory: the disk is measured by the server log on a real folder), and the
// treemap of the root with places=1, with and without entities=1; alternating rounds.
TEST_CASE("named places: a 6 M node home folder of a monorepo developer", "[.named]") {
  const auto shared = std::make_shared<const tree::Tree>(named_tree(6'000'000));
  const tree::Tree& tree = *shared;
  const auto rules = test::builtin_rules("/Users/me");
  std::vector<double> match_ms;
  std::vector<double> naming_ms;
  std::shared_ptr<const Index> index;
  std::shared_ptr<const Entities> entities;
  const ProbeIo io{
      .read_head = [](NodeRef place,
                      std::string_view file) -> std::expected<std::string, std::error_code> {
        if (file == "meta.json")
          return std::format("{{\"root\": \"/Users/me/work/t{}\"}}", place.value());
        return std::format("/Users/me/work/c{}\n", place.value());
      },
      .exists = [](std::string_view path) -> std::optional<bool> { return path.size() % 2 == 0; },
  };
  for (int round = 0; round < 5; ++round) {
    auto start = std::chrono::steady_clock::now();
    index = match(tree, rules);
    match_ms.push_back(elapsed_ms(start));
    start = std::chrono::steady_clock::now();
    entities = name_places(*index, tree, &io);
    naming_ms.push_back(elapsed_ms(start));
  }
  std::printf(
      "named places: %zu nodes, %zu matches, %zu named places, %u probes\n  match: median %.1f ms; "
      "naming after it: median %.2f ms (%.2f %% of the match)\n",
      tree.size(), index->matches().size(), entities->places().size(), entities->probed,
      median_of(match_ms), median_of(naming_ms), median_of(naming_ms) / median_of(match_ms) * 100);

  const api::ReadyScan scan{.id = 1, .tree = shared};
  const NodeRef caches = test::at(tree, "Library/Caches/JetBrains");
  for (const NodeRef shown : {tree::kRoot, caches}) {
    const query::TreemapRequest map{.width = 1260,
                                    .height = 930,
                                    .min_px = 3,
                                    .max_rects = 50000,
                                    .collapse = true,
                                    .label_size = query::LabelSize{.width = 40, .height = 14}};
    std::vector<double> plain_ms;
    std::vector<double> named_ms;
    std::size_t plain_bytes = 0;
    std::size_t named_bytes = 0;
    for (int round = 0; round < 8; ++round) {
      for (const bool named : {round % 2 == 0, round % 2 != 0}) {
        const auto start = std::chrono::steady_clock::now();
        const query::TreemapResult result = query::treemap(tree, shown, map);
        api::MapRules parts{.stamp = api::RulesStamp{.ready = true, .revision = 1},
                            .places = api::map_places(*index, result),
                            .entities = named,
                            .named = entities.get()};
        const std::string body = api::treemap_body(scan, shown, map, result, parts);
        (named ? named_ms : plain_ms).push_back(elapsed_ms(start));
        (named ? named_bytes : plain_bytes) = body.size();
      }
    }
    std::printf(
        "  treemap of %s at 1260 x 930 with places=1: median %.2f ms without entities, %.2f ms "
        "with (%+.2f ms); body %zu → %zu bytes\n",
        shown == tree::kRoot ? "the home folder" : "Library/Caches/JetBrains", median_of(plain_ms),
        median_of(named_ms), median_of(named_ms) - median_of(plain_ms), plain_bytes, named_bytes);
  }
}

// Run by hand: MAIOR_RULES_BENCH_DUMP=<file of layout-bench> rules_bench "[.entity-dump]".
TEST_CASE("entities: a dumped tree", "[.entity-dump]") {
  const char* file = std::getenv("MAIOR_RULES_BENCH_DUMP");
  const char* home = std::getenv("HOME");
  REQUIRE(file != nullptr);
  REQUIRE(home != nullptr);
  auto dump = layout::read_dump(file);
  REQUIRE(dump);
  measure_entities(std::make_shared<const tree::Tree>(std::move(dump->tree)), home, "dump");
}

}  // namespace
}  // namespace maior::rules
