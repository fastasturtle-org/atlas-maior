#include "support/sample_tree.h"

#include <format>
#include <random>
#include <vector>

#include "tree/builder.h"

namespace maior::test {

tree::Tree sample_tree() {
  tree::TreeBuilder builder("/r");
  builder.set_times(tree::kRoot, {.created = 1, .modified = 2});
  const auto a = builder.add_dir(tree::kRoot, "a", 0, {.created = 10, .modified = 500});
  builder.add_file(a, "x", 100, 90, {.created = 20, .modified = 100});
  builder.add_file(a, "y", 300, 250, {.created = 30, .modified = 300});
  builder.add_dir(a, "empty", 0, {.created = 40, .modified = 700});
  builder.add_file(tree::kRoot, "z", 50, 50);
  const auto b = builder.add_dir(tree::kRoot, "b", 0, {.created = 50, .modified = 60});
  builder.add_file(b, "w", 1000, 1, {.created = 70, .modified = 80});
  return std::move(builder).build();
}

tree::Tree random_tree(std::uint32_t seed, std::uint32_t nodes) {
  std::mt19937 random(seed);
  tree::TreeBuilder builder("/random");
  std::vector<tree::NodeRef> dirs{tree::kRoot};
  for (std::uint32_t i = 1; i < nodes; ++i) {
    const tree::NodeRef parent = dirs[random() % dirs.size()];
    const std::uint64_t size = random() % 3 == 0 ? 0 : random() % 100000;
    if (random() % 4 == 0) {
      dirs.push_back(builder.add_dir(parent, std::format("d{}", i), 4096));
    } else {
      builder.add_file(parent, std::format("f{}.txt", i), size, size / 2);
    }
  }
  return std::move(builder).build();
}

tree::NodeRef find_child(const tree::Tree& tree, tree::NodeRef parent, std::string_view name) {
  for (const tree::NodeRef child : tree.children(parent)) {
    if (tree.name(child) == name) return child;
  }
  return tree::kNoNode;
}

}  // namespace maior::test
