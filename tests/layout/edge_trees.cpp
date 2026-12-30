#include "layout/edge_trees.h"

#include <array>
#include <format>
#include <random>
#include <string_view>

#include "support/sample_tree.h"
#include "support/synthetic_tree.h"
#include "tree/builder.h"

namespace maior::layout {
namespace {

using tree::NodeRef;
using tree::NodeTimes;
using tree::TreeBuilder;

constexpr std::uint64_t kTiB = 1ULL << 40;
constexpr UnixTime kNow = 1'800'000'000;

const std::string kLongName(255, 'n');

}  // namespace

tree::Tree one_node() { return TreeBuilder("/only").build(); }

tree::Tree wide_folder(std::uint32_t files) {
  std::mt19937 random(5);
  TreeBuilder builder("/wide");
  builder.reserve(files + 1, files * 12);
  for (std::uint32_t i = 0; i < files; ++i) {
    const std::uint64_t logical = random() % 100'000;
    builder.add_file(tree::kRoot, std::format("file-{:07}.dat", i), (logical + 4095) / 4096 * 4096,
                     logical, {.created = kNow - i, .modified = kNow - i % 7});
  }
  return std::move(builder).build();
}

tree::Tree deep_chain(std::uint32_t depth) {
  TreeBuilder builder("/deep", 4096);
  NodeRef at = tree::kRoot;
  for (std::uint32_t i = 0; i < depth; ++i) {
    builder.add_file(at, "f", 4096, 10, {.created = kNow, .modified = kNow - i});
    at = builder.add_dir(at, i % 2 == 0 ? "d" : "dd", 4096, {.created = kNow, .modified = kNow});
  }
  return std::move(builder).build();
}

tree::Tree odd_sizes() {
  TreeBuilder builder("/sizes", 1);
  const NodeRef big = builder.add_dir(tree::kRoot, "big");
  builder.add_file(big, "4-pib", 1ULL << 52, (1ULL << 52) - 1);
  builder.add_file(big, "16-tib-blocks", 16 * kTiB, 16 * kTiB);
  builder.add_file(big, "over-32-bits-of-blocks", 16 * kTiB + 4096, 16 * kTiB + 1);
  builder.add_file(big, "huge", 1ULL << 62, 1ULL << 62);
  builder.add_file(big, "sparse", 4096, 3 * kTiB + 17);
  const NodeRef odd = builder.add_dir(tree::kRoot, "odd", 512);
  for (const std::uint64_t allocated : {0ULL, 1ULL, 511ULL, 512ULL, 513ULL, 4095ULL, 4097ULL,
                                        12'345ULL, 4ULL << 30, (4ULL << 30) + 512}) {
    builder.add_file(odd, std::format("a{}", allocated), allocated, allocated);
    builder.add_file(odd, std::format("b{}", allocated), allocated, allocated + 1);
    builder.add_file(odd, std::format("c{}", allocated), allocated, allocated / 3);
  }
  builder.add_file(odd, "hard-link", 0, 1 << 20);
  builder.add_file(odd, "logical-4gib", 4ULL << 30, (4ULL << 30) - 1);
  builder.add_file(odd, "logical-32-bits", (1ULL << 32) + 4096, (1ULL << 32) - 1);
  return std::move(builder).build();
}

tree::Tree odd_times() {
  TreeBuilder builder("/times");
  builder.set_time_limit(kNow + 86'400);
  const std::array<UnixTime, 7> times{0, 1, 86'399, kNow, kNow + 1, kNoTime - 1, kNoTime};
  const NodeRef all = builder.add_dir(tree::kRoot, "all", 0, {.created = 5, .modified = 5});
  int k = 0;
  for (const UnixTime created : times) {
    for (const UnixTime modified : times) {
      builder.add_file(all, std::format("t{}", k++), 4096, 1,
                       {.created = created, .modified = modified});
    }
  }
  const NodeRef none = builder.add_dir(tree::kRoot, "unknown");
  builder.add_file(none, "x", 4096, 1);
  builder.add_dir(none, "empty", 0, {.created = kNoTime, .modified = 7});
  const NodeRef future = builder.add_dir(tree::kRoot, "future", 0, {.created = 9, .modified = 9});
  builder.add_file(future, "later", 4096, 1, {.created = kNoTime - 1, .modified = kNoTime - 1});
  return std::move(builder).build();
}

tree::Tree odd_names() {
  TreeBuilder builder("/names/");
  const std::array<std::string_view, 12> names{"",
                                               "a",
                                               kLongName,
                                               "\xff\xfe\xfd",
                                               "a\xc3",
                                               "e\xcc\x81t\xc3\xa9",
                                               "Отчёт.TXT",
                                               "node_modules",
                                               "index.js",
                                               "aaaaaaaaaaaaaaaaaaaaaaaaab",
                                               "aaaaaaaaaaaaaaaaaaaaaaaaaa",
                                               "a b c"};
  for (int d = 0; d < 20; ++d) {
    const NodeRef dir =
        builder.add_dir(tree::kRoot, names[static_cast<std::size_t>(d) % names.size()]);
    for (std::size_t i = 0; i < names.size(); ++i) {
      builder.add_file(dir, names[i], 4096 * (i % 3), i);
      if (i % 4 == 0) builder.add_dir(dir, names[(i + 5) % names.size()]);
    }
  }
  return std::move(builder).build();
}

tree::Tree mixed_tree(std::uint32_t seed, std::uint32_t nodes) {
  std::mt19937_64 random(seed);
  const auto pick = [&](std::size_t count) { return static_cast<std::size_t>(random() % count); };
  const std::array<std::string_view, 14> common{
      "",       "a",         kLongName,   "\xff\xfe", "node_modules", "index.js", "package.json",
      "README", "Отчёт.txt", "e\xcc\x81", ".git",     "__init__.py",  "lib",      "xx"};
  // Even seeds: almost every size a multiple of 4 KiB, as on APFS, so the 4 KiB unit and its
  // escapes are used.
  const bool rare_odd = seed % 2 == 0;
  std::uint64_t huge_left = 1ULL << 62;
  const auto allocated_of = [&]() -> std::uint64_t {
    const std::size_t choice = pick(10);
    if (rare_odd && (choice == 1 || choice == 2)) return 4096 * pick(100);
    switch (choice) {
      case 0:
        return 0;
      case 1:
        return random() % 100'000;  // any byte count
      case 2:
        return 512 * (random() % 100'000);
      case 3: {
        const std::uint64_t huge = (kTiB << pick(6)) + (rare_odd ? 0 : 512 * pick(3));
        if (huge > huge_left) return 4096;
        huge_left -= huge;
        return huge;
      }
      default:
        return 4096 * (random() % 2'000);
    }
  };
  const auto logical_of = [&](std::uint64_t allocated) -> std::uint64_t {
    switch (pick(8)) {
      case 0:
        return allocated;
      case 1:
        return random() % (1ULL << 34);
      case 2:
        return 0;
      default:
        return allocated - std::min<std::uint64_t>(allocated, random() % 4096);
    }
  };
  UnixTime run = kNow;
  const auto time_of = [&]() -> UnixTime {
    switch (pick(12)) {
      case 0:
        return 0;
      case 1:
        return kNoTime;
      case 2:
        return kNoTime - 1;
      case 3:
        run = static_cast<UnixTime>(kNow - random() % 300'000'000);
        return run;
      default:
        return run;
    }
  };

  TreeBuilder builder(seed % 2 == 0 ? "/mixed" : "/mixed/", 4096);
  builder.set_time_limit(kNow);
  std::vector<NodeRef> dirs{tree::kRoot};
  for (std::uint32_t i = 1; i < nodes; ++i) {
    // Mostly the newest folders: deep paths and long runs of siblings.
    const NodeRef parent =
        pick(3) == 0 ? dirs[pick(dirs.size())]
                     : dirs[dirs.size() - 1 - pick(std::min<std::size_t>(dirs.size(), 4))];
    const std::string name = pick(3) == 0
                                 ? std::string(common[pick(common.size())])
                                 : std::format("n{}{}", pick(50), pick(4) == 0 ? ".js" : "");
    const UnixTime modified = time_of();
    const NodeTimes times{.created = pick(5) == 0 ? time_of() : modified, .modified = modified};
    if (pick(4) == 0) {
      dirs.push_back(builder.add_dir(parent, name, pick(2) == 0 ? 0 : 4096, times));
    } else {
      const std::uint64_t allocated = allocated_of();
      builder.add_file(parent, name, allocated, logical_of(allocated), times);
    }
  }
  if (rare_odd) {
    for (const std::uint64_t odd : {1, 513, 4097}) {
      builder.add_file(tree::kRoot, "odd", odd, odd);  // an odd size makes its folders odd too
    }
  }
  return std::move(builder).build();
}

std::vector<NamedTree> edge_trees(std::uint32_t scale) {
  std::vector<NamedTree> trees{
      {"empty", [] { return tree::Tree(); }},
      {"one node", one_node},
      {"sample", test::sample_tree},
      {"odd sizes", odd_sizes},
      {"odd times", odd_times},
      {"odd names", odd_names},
      {"deep chain", [] { return deep_chain(10'000); }},
      {"wide folder", [scale] { return wide_folder(100'000 * scale); }},
      {"random", [scale] { return test::random_tree(3, 20'000 * scale); }},
      {"synthetic",
       [scale] {
         return test::synthetic_tree(
             {.seed = 11, .nodes = 30'000 * scale, .now = kNow, .projects = true});
       }},
  };
  for (std::uint32_t seed = 1; seed <= 4; ++seed) {
    trees.push_back({std::format("mixed {}", seed),
                     [seed, scale] { return mixed_tree(seed, (seed == 1 ? 50 : 5'000) * scale); }});
  }
  return trees;
}

}  // namespace maior::layout
