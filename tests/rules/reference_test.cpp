#include <catch2/catch_test_macros.hpp>
#include <format>
#include <random>

#include "rules/catalog.h"
#include "rules/matcher.h"
#include "rules/pattern.h"
#include "rules/rule_trees.h"
#include "tree/builder.h"

namespace maior::rules {
namespace {

using tree::NodeRef;
using tree::Tree;

constexpr std::array<std::string_view, 14> kNames{
    "a",     "b",     "build",  "out",        "node_modules",   "package.json",
    ".idea", "x.iml", "target", "Cargo.toml", "CMakeCache.txt", "f.log",
    "cache", "w"};

Tree random_named_tree(std::mt19937& random, std::uint32_t nodes) {
  tree::TreeBuilder builder("/home/me/w");
  std::vector<NodeRef> dirs{tree::kRoot};
  for (std::uint32_t i = 1; i < nodes; ++i) {
    const NodeRef parent = dirs[random() % dirs.size()];
    const std::string_view name = kNames[random() % kNames.size()];
    if (random() % 3 == 0) {
      builder.add_file(parent, name, random() % 1000, 1);
    } else {
      dirs.push_back(builder.add_dir(parent, name, 4096));
    }
  }
  return std::move(builder).build();
}

std::string pick(std::mt19937& random, std::span<const std::string_view> from) {
  return std::string(from[random() % from.size()]);
}

std::string random_rule(std::mt19937& random, int id) {
  static constexpr std::array<std::string_view, 7> kPaths{
      "~/w/*/build", "/home/**/out", "~/w/a", "/home/me/w/**/cache", "~/w/b/*", "~/w", "/home/me"};
  static constexpr std::array<std::string_view, 6> kGlobs{"*.iml", "b*", "*.json", "?", "c*", "x*"};
  std::string body;
  const unsigned anchor = random() % 4;
  if (anchor == 0) {
    body += std::format("path = \"{}\"\n", pick(random, kPaths));
  } else if (anchor == 1) {
    body += std::format("name = \"{}\"\n", pick(random, kGlobs));
  } else if (anchor == 2) {
    body += std::format("inside = [\"{}\"]\n", pick(random, kNames));
  } else {
    body += std::format("name = [\"{}\", \"{}\"]\n", pick(random, kNames), pick(random, kNames));
  }
  if (random() % 3 == 0) body += random() % 2 ? "kind = \"file\"\n" : "kind = \"folder\"\n";
  if (random() % 3 == 0) body += std::format("inside = [\"{}\"]\n", pick(random, kGlobs));
  if (random() % 3 == 0) body += std::format("next_to = [\"{}\"]\n", pick(random, kNames));
  if (random() % 4 == 0) body += std::format("not_inside = [\"{}\"]\n", pick(random, kGlobs));
  if (random() % 4 == 0) body += std::format("not_next_to = [\"{}\"]\n", pick(random, kNames));
  if (random() % 4 == 0) {
    body += std::format("ancestor_has = [\"{}\", \"{}\"]\n", pick(random, kNames),
                        pick(random, kNames));
  }
  if (random() % 4 == 0) body += std::format("ancestor_name = [\"{}\"]\n", pick(random, kNames));
  if (random() % 4 == 0) {
    body += std::format("not_ancestor_name = [\"{}\"]\n", pick(random, kNames));
  }
  if (random() % 4 == 0) body += std::format("ancestor_path = \"{}\"\n", pick(random, kPaths));
  if (random() % 5 == 0) {
    body += std::format("folder_holds = [\"{}/{}\"]\n", pick(random, kNames), pick(random, kNames));
  }
  // Two `inside` keys would be a TOML error: keep the first.
  body.insert(0, "\n");
  if (const auto first = body.find("\ninside"); first != std::string::npos) {
    const auto second = body.find("\ninside", first + 1);
    if (second != std::string::npos) body.erase(second + 1, body.find('\n', second + 1) - second);
  }
  body.erase(0, 1);
  return std::format("[[rule]]\nid = \"r{}\"\ntitle = \"R\"\nexplain = \"e\"\n{}", id, body);
}

bool name_is(std::string_view pattern, std::string_view name) {
  return has_wildcard(pattern) ? glob_match(pattern, name) : pattern == name;
}

bool child_named(const Tree& tree, NodeRef dir, std::string_view pattern, NodeRef except) {
  for (const NodeRef child : tree.children(dir)) {
    if (child != except && name_is(pattern, tree.name(child))) return true;
  }
  return false;
}

// Each place against each rule, with nothing carried down: the meaning of the conditions.
class Naive {
 public:
  Naive(const Tree& tree, const RuleSet& set) : tree_(tree), set_(set) {}

  std::uint16_t best(NodeRef node) const {
    for (std::size_t i = 0; i < set_.rules().size(); ++i) {
      if (holds(set_.rule(i), node)) return static_cast<std::uint16_t>(i);
    }
    return UINT16_MAX;
  }

 private:
  std::string name(NodeRef node) const {
    if (node != tree::kRoot) return std::string(tree_.name(node));
    return std::string(path_parts(tree_.name(node)).back());
  }

  // Paths of the folders above the place, the ones above the root included.
  std::vector<std::string> above(NodeRef node) const {
    std::vector<std::string> paths;
    std::string path = tree_.path(node);
    while (path != "/") {
      path = path.substr(0, path.rfind('/'));
      if (path.empty()) path = "/";
      paths.push_back(path);
    }
    return paths;
  }

  bool holds(const CompiledRule& rule, NodeRef node) const {
    const Rule& source = *rule.source;
    const bool dir = tree_.is_dir(node);
    if (source.kind == Kind::file && dir) return false;
    if (source.kind == Kind::folder && !dir) return false;
    const std::string own = name(node);
    if (!source.names.empty() &&
        std::ranges::none_of(source.names, [&](const auto& n) { return name_is(n, own); })) {
      return false;
    }
    const std::string path = tree_.path(node);
    if (!source.paths.empty() && std::ranges::none_of(source.paths, [&](const auto& p) {
          return compile_path(p, set_.home())->matches(path);
        })) {
      return false;
    }
    const NodeRef parent = tree_.parent(node);
    const std::vector<NodeRef> in_tree = tree_.ancestors(node);
    for (const Condition& condition : source.conditions) {
      const auto& values = condition.values;
      if (condition.key == "inside") {
        if (!dir || std::ranges::any_of(values, [&](const auto& v) {
              return !child_named(tree_, node, v, tree::kNoNode);
            })) {
          return false;
        }
      } else if (condition.key == "next_to") {
        if (parent == tree::kNoNode || std::ranges::any_of(values, [&](const auto& v) {
              return !child_named(tree_, parent, v, node);
            })) {
          return false;
        }
      } else if (condition.key == "not_inside") {
        if (dir && std::ranges::any_of(values, [&](const auto& v) {
              return child_named(tree_, node, v, tree::kNoNode);
            })) {
          return false;
        }
      } else if (condition.key == "not_next_to") {
        if (parent != tree::kNoNode && std::ranges::any_of(values, [&](const auto& v) {
              return child_named(tree_, parent, v, node);
            })) {
          return false;
        }
      } else if (condition.key == "folder_holds") {
        if (!dir || std::ranges::any_of(values, [&](const std::string& v) {
              const std::string_view value(v);
              const std::size_t slash = value.find('/');
              for (const NodeRef child : tree_.children(node)) {
                if (tree_.name(child) != value.substr(0, slash)) continue;
                return tree_.is_dir(child) &&
                       !child_named(tree_, child, value.substr(slash + 1), tree::kNoNode);
              }
              return true;
            })) {
          return false;
        }
      } else if (condition.key == "ancestor_has") {
        if (std::ranges::none_of(in_tree, [&](NodeRef a) {
              return std::ranges::all_of(
                  values, [&](const auto& v) { return child_named(tree_, a, v, tree::kNoNode); });
            })) {
          return false;
        }
      } else if (condition.key == "ancestor_name") {
        const auto paths = above(node);
        if (std::ranges::none_of(paths, [&](const std::string& p) {
              const auto parts = path_parts(p);
              return !parts.empty() && std::ranges::contains(values, parts.back());
            })) {
          return false;
        }
      } else if (condition.key == "not_ancestor_name") {
        const auto paths = above(node);
        if (std::ranges::any_of(paths, [&](const std::string& p) {
              const auto parts = path_parts(p);
              return !parts.empty() && std::ranges::contains(values, parts.back());
            })) {
          return false;
        }
      } else if (condition.key == "ancestor_path") {
        const auto pattern = compile_path(values.front(), set_.home());
        const auto paths = above(node);
        if (std::ranges::none_of(paths,
                                 [&](const std::string& p) { return pattern->matches(p); })) {
          return false;
        }
      }
    }
    return true;
  }

  const Tree& tree_;
  const RuleSet& set_;
};

TEST_CASE("the matcher gives what each place against each rule gives", "[rules]") {
  std::size_t matched = 0;
  std::size_t nested = 0;
  for (std::uint32_t seed = 1; seed <= 60; ++seed) {
    std::mt19937 random(seed);
    const Tree tree = random_named_tree(random, 300 + random() % 700);
    std::string text = "[group]\nid = \"g\"\ntitle = \"G\"\n";
    const int count = 3 + static_cast<int>(random() % 10);
    for (int i = 0; i < count; ++i) text += random_rule(random, i);
    const auto set = test::user_rules(text, "/home/me");
    const auto index = match(tree, set);
    REQUIRE(index);

    const Naive naive(tree, *set);
    std::vector<std::uint16_t> expected(tree.size(), UINT16_MAX);
    for (std::uint32_t i = 0; i < tree.size(); ++i) expected[i] = naive.best(NodeRef(i));
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
      const Match* found = index->find(NodeRef(i));
      const std::uint16_t got = found == nullptr ? UINT16_MAX : found->rule;
      INFO("seed " << seed << ", " << tree.path(NodeRef(i)) << "\n" << text);
      REQUIRE(got == expected[i]);
      if (found == nullptr) continue;
      const auto ancestors = tree.ancestors(NodeRef(i));
      const bool repeated =
          std::ranges::any_of(ancestors, [&](NodeRef up) { return expected[up.value()] == got; });
      REQUIRE(found->repeated == repeated);
      ++matched;
      if (repeated) ++nested;
    }
  }
  // The random rules must really match, or the comparison says little.
  CHECK(matched > 3000);
  CHECK(nested > 0);
}

}  // namespace
}  // namespace maior::rules
