#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "query/breakdown.h"
#include "query/search.h"
#include "query/treemap.h"
#include "support/synthetic_tree.h"

namespace maior::query {
namespace {

constexpr UnixTime kNow = 1'800'000'000;

void measure(std::string_view what, const std::function<std::size_t()>& run) {
  std::vector<double> times;
  std::size_t result = 0;
  for (int i = 0; i < 5; ++i) {
    const auto start = std::chrono::steady_clock::now();
    result = run();
    times.push_back(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count());
  }
  std::ranges::sort(times);
  std::printf("%-34.*s median %8.1f ms (min %.1f, max %.1f)  result %zu\n",
              static_cast<int>(what.size()), what.data(), times[2], times[0], times[4], result);
}

// By hand: query_tests "[.bench]"; MAIOR_BENCH_NODES sets the size (default 5 M).
TEST_CASE("queries on a home-like tree of millions of nodes", "[.bench]") {
  const char* nodes_env = std::getenv("MAIOR_BENCH_NODES");
  const std::uint32_t nodes = nodes_env ? std::stoul(nodes_env) : 5'000'000;
  const auto built = std::chrono::steady_clock::now();
  const tree::Tree tree =
      test::synthetic_tree({.seed = 7, .nodes = nodes, .now = kNow, .projects = true});
  std::printf(
      "built %zu nodes in %.0f ms\n", tree.size(),
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - built).count());
  measure("search 'photos'", [&] { return search(tree, SearchQuery("photos")).total; });
  measure("search 'file-12 js'", [&] { return search(tree, SearchQuery("file-12 js")).total; });
  measure("search 'отчёты'", [&] { return search(tree, SearchQuery("отчёты")).total; });
  measure("treemap 1600x1000 with labels", [&] {
    return treemap(tree, tree::kRoot,
                   {.width = 1600,
                    .height = 1000,
                    .collapse = true,
                    .label_size = LabelSize{.width = 40, .height = 14},
                    .age_reference = kNow})
        .rects.size();
  });
  const auto groups = file_groups(tree);
  measure("root by file type and age", [&] {
    const auto result = breakdown(tree, tree::kRoot, groups, kNow);
    std::uint64_t sum = 0;
    for (const auto& group : result.groups) sum += group.allocated + group.logical + group.files;
    for (const auto& age : result.ages) sum += age.allocated + age.logical + age.files;
    return sum;
  });
}

}  // namespace
}  // namespace maior::query
