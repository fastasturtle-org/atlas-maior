#include "rules/rule_trees.h"

#include <catch2/catch_test_macros.hpp>
#include <charconv>
#include <map>

#include "rules/builtin.h"
#include "rules/catalog.h"
#include "rules/pattern.h"
#include "tree/builder.h"

namespace maior::test {

tree::Tree rule_tree(std::string_view root, std::initializer_list<std::string_view> entries) {
  tree::TreeBuilder builder(root);
  std::map<std::string, tree::NodeRef, std::less<>> dirs{{"", tree::kRoot}};
  const auto folder = [&](std::string_view path) {
    tree::NodeRef parent = tree::kRoot;
    std::string so_far;
    for (const std::string_view name : rules::path_parts(path)) {
      if (!so_far.empty()) so_far += '/';
      so_far += name;
      auto found = dirs.find(so_far);
      if (found == dirs.end()) {
        found = dirs.emplace(so_far, builder.add_dir(parent, name, 0)).first;
      }
      parent = found->second;
    }
    return parent;
  };
  for (std::string_view entry : entries) {
    if (entry.ends_with('/')) {
      folder(entry);
      continue;
    }
    std::uint64_t size = 10;
    if (const auto eq = entry.find('='); eq != std::string_view::npos) {
      std::from_chars(entry.data() + eq + 1, entry.data() + entry.size(), size);
      entry = entry.substr(0, eq);
    }
    const std::size_t slash = entry.rfind('/');
    const tree::NodeRef parent =
        slash == std::string_view::npos ? tree::kRoot : folder(entry.substr(0, slash));
    builder.add_file(parent, slash == std::string_view::npos ? entry : entry.substr(slash + 1),
                     size, size);
  }
  return std::move(builder).build();
}

tree::NodeRef at(const tree::Tree& tree, std::string_view below) {
  tree::NodeRef node = tree::kRoot;
  for (const std::string_view name : rules::path_parts(below)) {
    tree::NodeRef next = tree::kNoNode;
    for (const tree::NodeRef child : tree.children(node)) {
      if (tree.name(child) == name) next = child;
    }
    if (next == tree::kNoNode) return next;
    node = next;
  }
  return node;
}

std::shared_ptr<const rules::RuleSet> user_rules(std::string_view toml, std::string_view home,
                                                 const rules::Settings& settings) {
  const std::vector<rules::SourceFile> files{{.name = "test.toml", .text = std::string(toml)}};
  auto catalog = std::make_shared<rules::Catalog>(rules::load_catalog({}, files));
  std::string text;
  for (const rules::LoadError& error : catalog->errors) {
    text += std::to_string(error.line) + ": " + error.message + "\n";
  }
  INFO(text);
  REQUIRE(catalog->errors.empty());
  std::vector<rules::LoadError> errors;
  auto set = rules::RuleSet::compile(catalog, settings, std::string(home), errors);
  REQUIRE(errors.empty());
  return set;
}

std::shared_ptr<const rules::RuleSet> builtin_rules(std::string_view home,
                                                    const rules::Settings& settings) {
  const auto sources = rules::builtin_sources();
  auto catalog = std::make_shared<rules::Catalog>(rules::load_catalog(sources, {}));
  std::string text;
  for (const rules::LoadError& error : catalog->errors) {
    text += error.file + ":" + std::to_string(error.line) + ": " + error.message + "\n";
  }
  INFO(text);
  REQUIRE(catalog->errors.empty());
  std::vector<rules::LoadError> errors;
  auto set = rules::RuleSet::compile(catalog, settings, std::string(home), errors);
  REQUIRE(errors.empty());
  return set;
}

std::string rule_of(const rules::Index& index, const tree::Tree& tree, std::string_view below) {
  const tree::NodeRef node = at(tree, below);
  REQUIRE(node != tree::kNoNode);
  const rules::Match* match = index.find(node);
  return match == nullptr ? std::string() : index.rules().rule(match->rule).id;
}

}  // namespace maior::test
