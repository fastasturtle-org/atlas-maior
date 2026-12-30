// shape-bench <nodes>... times make_shape and its file write for synthetic trees.
// Each size runs five times in a temporary folder.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <print>
#include <string>
#include <vector>

#include "store/protected_paths.h"
#include "store/shape.h"
#include "support/synthetic_tree.h"
#include "support/temp_dir.h"

using namespace maior;

namespace {

double ms_since(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
      .count();
}

double median(std::vector<double> values) {
  std::ranges::sort(values);
  return values[values.size() / 2];
}

}  // namespace

int main(int argc, char** argv) {
  const test::TempDir temp;
  const auto dir = temp.path() / "last-scan";
  std::filesystem::create_directory(dir);
  std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace);
  const std::vector<std::string> homes{"/Users/me"};
  const auto folders = store::protected_folders(homes);
  for (int i = 1; i < argc; ++i) {
    const auto nodes = static_cast<std::uint32_t>(std::stoul(argv[i]));
    const tree::Tree tree = test::synthetic_tree({.seed = 5, .nodes = nodes});
    std::vector<double> make;
    std::vector<double> write;
    std::size_t blocks = 0;
    for (int run = 0; run < 5; ++run) {
      auto start = std::chrono::steady_clock::now();
      const auto shape = store::make_shape(tree, 1, store::new_salt(), 1, folders);
      make.push_back(ms_since(start));
      blocks = shape.blocks.size();
      start = std::chrono::steady_clock::now();
      if (!store::save(dir / "bench.shape", shape)) {
        std::println(stderr, "the save failed");
        return 1;
      }
      write.push_back(ms_since(start));
    }
    std::println(
        "{} nodes, {} blocks: make_shape median {:.1f} ms (min {:.1f}, max {:.1f}); "
        "write median {:.2f} ms (min {:.2f}, max {:.2f})",
        tree.size(), blocks, median(make), std::ranges::min(make), std::ranges::max(make),
        median(write), std::ranges::min(write), std::ranges::max(write));
  }
  return 0;
}
