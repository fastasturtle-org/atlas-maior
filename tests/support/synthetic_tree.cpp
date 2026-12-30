#include "support/synthetic_tree.h"

#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include "tree/builder.h"

namespace maior::test {
namespace {

using tree::NodeRef;

constexpr std::array<std::string_view, 16> kExtensions = {
    "js", "ts",    "json", "jpg", "png", "mov", "pdf", "txt",
    "o",  "class", "log",  "zip", "md",  "h",   "cpp", "dat"};
constexpr std::array<std::string_view, 16> kFolders = {
    "src",    "lib",   "assets", "Photos", "docs",   "test",    "Documents", "cache",
    "Отчёты", "build", "data",   "images", "vendor", "Library", "Projects",  "Downloads"};

class Random {
 public:
  explicit Random(std::uint32_t seed) : engine_(seed) {}
  std::uint32_t below(std::uint32_t n) { return engine_() % n; }
  bool one_in(std::uint32_t n) { return below(n) == 0; }
  // Box-Muller from the engine, so the numbers do not depend on the library's distributions.
  double normal() {
    const double u = (engine_() + 1.0) / 4294967297.0;
    const double v = engine_() / 4294967296.0;
    return std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * std::numbers::pi * v);
  }

 private:
  std::mt19937 engine_;
};

}  // namespace

tree::Tree synthetic_tree(const SyntheticOptions& options) {
  Random random(options.seed);
  tree::TreeBuilder builder(options.root, 4096);
  builder.reserve(options.nodes, std::size_t{options.nodes} * 16);
  const auto time = [&]() -> tree::NodeTimes {
    if (options.now == kNoTime || random.one_in(20)) return {};
    const std::int64_t back = random.one_in(200) ? -std::int64_t{random.below(10 * kSecondsPerDay)}
                                                 : random.below(5 * 365 * kSecondsPerDay);
    const UnixTime at = to_unix_time(std::int64_t{options.now} - back);
    return {.created = at, .modified = at};
  };
  const auto file_size = [&] {
    const double bytes = std::exp(9.0 + 2.6 * random.normal());
    return static_cast<std::uint64_t>(std::min(bytes, 64e9));
  };

  struct Folder {
    NodeRef ref;
    std::uint32_t depth;
  };
  std::vector<Folder> folders{{tree::kRoot, 0}};
  std::size_t at = 0;
  std::uint32_t made = 1;
  const auto add_dir = [&](NodeRef parent, std::uint32_t depth, std::string_view name) {
    folders.push_back({builder.add_dir(parent, name, 0, time()), depth});
    ++made;
    return folders.size() - 1;
  };
  const auto add_file = [&](NodeRef parent, std::string_view name, std::uint64_t logical) {
    // Whole 4 KiB blocks; 1 in 500 sparse.
    const std::uint64_t blocks = (logical + 4095) / 4096 * 4096;
    builder.add_file(parent, name, random.one_in(500) ? blocks / 16 : blocks, logical, time());
    ++made;
  };
  while (made < options.nodes) {
    const Folder here = folders[at];
    const std::uint32_t step = random.below(100);
    if (options.projects && step == 0 && here.depth < 12) {
      const std::size_t project =
          add_dir(here.ref, here.depth + 1, std::format("project-{}", made));
      const NodeRef p = folders[project].ref;
      switch (random.below(4)) {
        case 0:
          add_file(p, "package.json", 900);
          add_dir(p, here.depth + 2, "node_modules");
          break;
        case 1:
          add_dir(p, here.depth + 2, ".git");
          break;
        case 2: {
          const std::size_t build = add_dir(p, here.depth + 2, "build");
          add_file(folders[build].ref, "CMakeCache.txt", 40'000);
          break;
        }
        default:
          add_dir(p, here.depth + 2, "__pycache__");
      }
      at = project;
    } else if (step < 10 && here.depth < 18) {
      const std::string_view base = kFolders[random.below(std::uint32_t{kFolders.size()})];
      at = add_dir(here.ref, here.depth + 1, std::format("{}-{}", base, made));
    } else if (step < 16) {
      // Back up to a random folder: keeps most of the tree at middle depth.
      at = random.below(static_cast<std::uint32_t>(folders.size()));
    } else {
      const std::string_view ext = kExtensions[random.below(std::uint32_t{kExtensions.size()})];
      add_file(here.ref, std::format("file-{}.{}", made, ext), file_size());
    }
  }
  return std::move(builder).build();
}

}  // namespace maior::test
