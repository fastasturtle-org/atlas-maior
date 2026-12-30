#pragma once

#include <cstdint>
#include <string_view>

#include "tree/tree.h"
#include "util/unix_time.h"

namespace maior::test {

// A tree close to a real home folder, in memory, the same for each seed: depth by a random walk
// (most files 4 to 10 folders deep), many small files and a long tail of large ones (log-normal,
// median about 8 KB), common names and extensions, some Cyrillic names. For tests and benchmarks
// of treemap, query, search and rules at 1 M to 10 M nodes; random_tree() is the plain one.
struct SyntheticOptions {
  std::uint32_t seed = 1;
  std::uint32_t nodes = 100'000;
  std::string_view root = "/Users/me";
  // Modified times over the 5 years before `now`; 1 in 20 unknown, 1 in 200 up to 10 days later.
  // kNoTime: no times.
  UnixTime now = kNoTime;
  // Project folders: package.json with node_modules, .git, build with CMakeCache.txt, __pycache__.
  bool projects = false;
};

[[nodiscard]] tree::Tree synthetic_tree(const SyntheticOptions& options);

}  // namespace maior::test
