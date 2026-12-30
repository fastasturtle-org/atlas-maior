#include "rules/matcher.h"

#include <catch2/catch_test_macros.hpp>
#include <format>

#include "rules/catalog.h"
#include "rules/rule_trees.h"
#include "rules/scope.h"
#include "support/sample_tree.h"

namespace maior::rules {
namespace {

using test::at;
using test::rule_of;
using test::rule_tree;
using test::user_rules;

std::string group(std::string_view rules) {
  return std::format("[group]\nid = \"g\"\ntitle = \"G\"\n{}", rules);
}

std::string rule(std::string_view id, std::string_view body) {
  return std::format("[[rule]]\nid = \"{}\"\ntitle = \"{}\"\nexplain = \"e\"\n{}\n", id, id, body);
}

TEST_CASE("name anywhere, with a kind", "[rules]") {
  const auto tree = rule_tree("/w", {"a/.DS_Store", ".DS_Store/", "b/c/.DS_Store", "x"});
  const auto set = user_rules(group(rule("ds", "name = \".DS_Store\"\nkind = \"file\"")));
  const auto index = match(tree, set);
  REQUIRE(index);
  CHECK(rule_of(*index, tree, "a/.DS_Store") == "g/ds");
  CHECK(rule_of(*index, tree, "b/c/.DS_Store") == "g/ds");
  CHECK(rule_of(*index, tree, ".DS_Store").empty());
  CHECK(rule_of(*index, tree, "x").empty());
}

TEST_CASE("a name glob", "[rules]") {
  const auto tree = rule_tree("/w", {"a/x.log", "a/x.log.1", "b.log/"});
  const auto set = user_rules(group(rule("log", "name = \"*.log\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/x.log") == "g/log");
  CHECK(rule_of(*index, tree, "b.log") == "g/log");
  CHECK(rule_of(*index, tree, "a/x.log.1").empty());
}

TEST_CASE("a path pattern with the home and a glob", "[rules]") {
  const auto tree = rule_tree("/home/me", {"Library/Caches/a/f", "Library/Caches/b.db",
                                           "Library/Caches2/c/", "x/Library/Caches/d/"});
  const auto set =
      user_rules(group(rule("cache", "path = \"~/Library/Caches/*\"\nkind = \"folder\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "Library/Caches/a") == "g/cache");
  CHECK(rule_of(*index, tree, "Library/Caches/b.db").empty());
  CHECK(rule_of(*index, tree, "Library/Caches2/c").empty());
  CHECK(rule_of(*index, tree, "x/Library/Caches/d").empty());
}

TEST_CASE("a rule with markers takes no folder right in the home folder unless it says so",
          "[rules]") {
  const auto tree =
      rule_tree("/home", {"me/settings.gradle", "me/.gradle/keys", "me/p/settings.gradle",
                          "me/p/.gradle/x", "me/meta/CMakeCache.txt"});
  const auto guarded =
      user_rules(group(rule("cache", "name = \".gradle\"\nnext_to = [\"settings.gradle\"]") +
                       rule("cmake", "inside = [\"CMakeCache.txt\"]")),
                 "/home/me");
  const auto index = match(tree, guarded);
  CHECK(rule_of(*index, tree, "me/.gradle").empty());
  CHECK(rule_of(*index, tree, "me/p/.gradle") == "g/cache");
  CHECK(rule_of(*index, tree, "me/meta").empty());
  const auto allowed = user_rules(
      group(
          rule("cache", "name = \".gradle\"\nnext_to = [\"settings.gradle\"]\nhome_child = true")),
      "/home/me");
  CHECK(rule_of(*match(tree, allowed), tree, "me/.gradle") == "g/cache");
}

TEST_CASE("a path that starts above the scan root", "[rules]") {
  const auto tree = rule_tree("/home/me/Library", {"Caches/a/", "Logs/b/"});
  const auto set = user_rules(group(rule("cache", "path = \"~/Library/Caches/*\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "Caches/a") == "g/cache");
  CHECK(rule_of(*index, tree, "Logs/b").empty());
}

TEST_CASE("a double star path", "[rules]") {
  const auto tree = rule_tree("/w", {"p/x/out/", "p/out/", "q/out/", "p/x/y/out/f"});
  const auto set = user_rules(group(rule("out", "path = \"/w/p/**/out\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "p/out") == "g/out");
  CHECK(rule_of(*index, tree, "p/x/out") == "g/out");
  CHECK(rule_of(*index, tree, "p/x/y/out") == "g/out");
  CHECK(rule_of(*index, tree, "q/out").empty());
}

TEST_CASE("inside: a child with a name or a glob", "[rules]") {
  const auto tree =
      rule_tree("/w", {"a/build/CMakeCache.txt", "b/build/x.txt", "c/build/", "d/CMakeCache.txt"});
  const auto set = user_rules(group(rule("cmake",
                                         "name = \"build\"\n"
                                         "inside = [\"CMake*.txt\"]")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/build") == "g/cmake");
  CHECK(rule_of(*index, tree, "b/build").empty());
  CHECK(rule_of(*index, tree, "c/build").empty());
}

TEST_CASE("inside alone finds its folders by the marker", "[rules]") {
  const auto tree = rule_tree(
      "/w", {"a/release/CMakeCache.txt", "a/CMakeCache.txt/", "b/x.txt", "c/debug/CMakeCache.txt"});
  const auto set =
      user_rules(group(rule("cmake", "kind = \"folder\"\ninside = [\"CMakeCache.txt\"]")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/release") == "g/cmake");
  CHECK(rule_of(*index, tree, "c/debug") == "g/cmake");
  CHECK(rule_of(*index, tree, "a") == "g/cmake");
  CHECK(rule_of(*index, tree, "b").empty());
}

TEST_CASE("not inside and not next to", "[rules]") {
  const auto tree = rule_tree("/w", {"a/build/CMakeCache.txt", "b/build/CMakeCache.txt",
                                     "b/build/CMakeLists.txt", "c/out/", "c/keep", "d/out/"});
  const auto set = user_rules(
      group(rule("cmake", "inside = [\"CMakeCache.txt\"]\nnot_inside = [\"CMakeLists.*\"]") +
            rule("out", "name = \"out\"\nnot_next_to = [\"keep\"]")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/build") == "g/cmake");
  CHECK(rule_of(*index, tree, "b/build").empty());
  CHECK(rule_of(*index, tree, "c/out").empty());
  CHECK(rule_of(*index, tree, "d/out") == "g/out");
}

TEST_CASE("folder holds: a file child, or a folder child that holds the name", "[rules]") {
  const auto tree = rule_tree("/w", {"a/.git/HEAD", "b/.git", "c/.git/", "d/.git/config", "e/src/",
                                     "f/.git/HEAD/", "g/.git/x/HEAD"});
  const auto set = user_rules(
      group(rule("co", "kind = \"folder\"\ninside = [\".git\"]\nfolder_holds = [\".git/HEAD\"]")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a") == "g/co");
  CHECK(rule_of(*index, tree, "b") == "g/co");
  CHECK(rule_of(*index, tree, "c").empty());
  CHECK(rule_of(*index, tree, "d").empty());
  CHECK(rule_of(*index, tree, "e").empty());
  // Any kind of HEAD counts; only a direct child does.
  CHECK(rule_of(*index, tree, "f") == "g/co");
  CHECK(rule_of(*index, tree, "g").empty());
}

TEST_CASE("next to: a sibling, not the place itself", "[rules]") {
  const auto tree = rule_tree("/w", {"a/package.json", "a/node_modules/", "b/node_modules/",
                                     "c/package.json/", "c/node_modules/", "package.json/"});
  const auto set = user_rules(group(rule("nm",
                                         "name = \"node_modules\"\n"
                                         "next_to = [\"package.json\"]")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/node_modules") == "g/nm");
  CHECK(rule_of(*index, tree, "b/node_modules").empty());
  CHECK(rule_of(*index, tree, "c/node_modules") == "g/nm");
  const auto self = user_rules(group(rule("pj",
                                          "name = \"package.json\"\n"
                                          "next_to = [\"package.json\"]")));
  CHECK(rule_of(*match(tree, self), tree, "a/package.json").empty());
}

TEST_CASE("ancestor has markers: the out folder of the monorepo", "[rules]") {
  const auto tree =
      rule_tree("/w", {"ij/.idea/", "ij/intellij.idea.community.main.iml", "ij/a/b/out/", "ij/out/",
                       "other/.idea/", "other/a/out/", "half/intellij.idea.community.main.iml",
                       "half/x/.idea/", "half/x/out/"});
  const auto set = user_rules(group(rule(
      "out", "name = \"out\"\nancestor_has = [\".idea\", \"intellij.idea.community.main.iml\"]")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "ij/a/b/out") == "g/out");
  CHECK(rule_of(*index, tree, "ij/out") == "g/out");
  CHECK(rule_of(*index, tree, "other/a/out").empty());
  // The markers must be in one folder.
  CHECK(rule_of(*index, tree, "half/x/out").empty());
}

TEST_CASE("ancestor name and ancestor path", "[rules]") {
  const auto tree =
      rule_tree("/home/me/work", {"proj/target/", "lib/proj/target/", "x/target/", "y/z/target/"});
  const auto named = user_rules(group(rule("t",
                                           "name = \"target\"\n"
                                           "ancestor_name = [\"proj\", \"me\"]")));
  const auto by_name = match(tree, named);
  CHECK(rule_of(*by_name, tree, "proj/target") == "g/t");
  CHECK(rule_of(*by_name, tree, "lib/proj/target") == "g/t");
  // "me" is above the scan root.
  CHECK(rule_of(*by_name, tree, "x/target") == "g/t");

  const auto pathed = user_rules(group(rule("t",
                                            "name = \"target\"\n"
                                            "ancestor_path = \"~/work/y\"")));
  const auto by_path = match(tree, pathed);
  CHECK(rule_of(*by_path, tree, "y/z/target") == "g/t");
  CHECK(rule_of(*by_path, tree, "x/target").empty());
  const auto above = user_rules(group(rule("t",
                                           "name = \"target\"\n"
                                           "ancestor_path = \"~\"")));
  CHECK(rule_of(*match(tree, above), tree, "x/target") == "g/t");
}

TEST_CASE("an exact path beats a glob, which beats a name", "[rules]") {
  const auto tree = rule_tree("/home/me", {"Library/Caches/JetBrains/x/", "Library/Caches/A/"});
  const auto set = user_rules(group(rule("any", "path = \"~/Library/Caches/*\"") +
                                    rule("jb", "path = \"~/Library/Caches/JetBrains\"") +
                                    rule("named", "name = \"JetBrains\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "Library/Caches/JetBrains") == "g/jb");
  CHECK(rule_of(*index, tree, "Library/Caches/A") == "g/any");
}

TEST_CASE("more conditions win, then the earlier rule", "[rules]") {
  const auto tree = rule_tree("/w", {"a/build/", "a/build.gradle", "b/build/"});
  const auto set = user_rules(group(rule("plain", "name = \"build\"") +
                                    rule("gradle",
                                         "name = \"build\"\n"
                                         "next_to = [\"build.gradle*\"]") +
                                    rule("later", "name = \"build\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/build") == "g/gradle");
  CHECK(rule_of(*index, tree, "b/build") == "g/plain");
}

TEST_CASE("a user rule beats a built-in rule", "[rules]") {
  const std::vector<SourceFile> builtin{{.name = "b.toml",
                                         .text = "[group]\nid = \"b\"\ntitle = \"B\"\n" +
                                                 rule("exact", "path = \"/w/node_modules\"")}};
  const std::vector<SourceFile> user{
      {.name = "u.toml", .text = group(rule("nm", "name = \"node_modules\""))}};
  auto catalog = std::make_shared<Catalog>(load_catalog(builtin, user));
  std::vector<LoadError> errors;
  const auto set = RuleSet::compile(catalog, {}, "/home", errors);
  const auto tree = rule_tree("/w", {"node_modules/"});
  CHECK(rule_of(*match(tree, set), tree, "node_modules") == "g/nm");
}

TEST_CASE("nested places are listed separately without double counting a rule", "[rules]") {
  const auto tree = rule_tree(
      "/w", {"a/package.json", "a/node_modules/x/package.json",
             "a/node_modules/x/node_modules/y=500", "a/node_modules/z=100", "g/.git/f=7"});
  const auto set =
      user_rules(group(rule("nm", "name = \"node_modules\"\nnext_to = [\"package.json\"]") +
                       rule("git", "name = \".git\"") + rule("f", "name = \"f\"")));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "a/node_modules/x/node_modules") == "g/nm");
  const Match* inner = index->find(at(tree, "a/node_modules/x/node_modules"));
  REQUIRE(inner != nullptr);
  CHECK(inner->repeated);

  std::vector<std::string> places;
  for (const Match& place : index->places()) places.push_back(tree.path(tree::NodeRef(place.node)));
  CHECK(places == std::vector<std::string>{"/w/a/node_modules", "/w/a/node_modules/x/node_modules",
                                           "/w/g/.git", "/w/g/.git/f"});
  const RuleCount& nm = index->counts()[*set->find("g/nm")];
  CHECK(nm.places == 2);
  CHECK(nm.allocated == 610);
  const auto local = counts_in(*index, tree, Subtree(tree, at(tree, "a/node_modules/x")));
  CHECK(local[*set->find("g/nm")].places == 1);
  CHECK(local[*set->find("g/nm")].allocated == 500);
}

TEST_CASE("disabled rules do not match", "[rules]") {
  const auto tree =
      rule_tree("/home/me", {".m2/repository/x=50", "p/node_modules/a/b=5", "p/package.json",
                             "q/node_modules/c=9", "q/package.json"});
  const std::string text =
      group(rule("m2", "path = \"~/.m2/repository\"") +
            rule("nm", "name = \"node_modules\"\nnext_to = [\"package.json\"]") +
            rule("b", "name = \"b\""));
  Settings settings;
  settings.off.push_back("g/b");
  const auto set = user_rules(text, "/home/me", settings);
  CHECK_FALSE(set->find("g/b"));
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, ".m2/repository") == "g/m2");
  CHECK(rule_of(*index, tree, "p/node_modules/a/b").empty());
  const Match* p = index->find(at(tree, "p/node_modules"));
  const Match* q = index->find(at(tree, "q/node_modules"));
  REQUIRE(p != nullptr);
  REQUIRE(q != nullptr);
}

TEST_CASE("a stop request ends the walk", "[rules]") {
  const auto tree = test::random_tree(1, 40000);
  std::stop_source stop;
  stop.request_stop();
  const auto set = user_rules(group(rule("f", "name = \"f1.txt\"")));
  CHECK(match(tree, set, stop.get_token()) == nullptr);
  CHECK(match(tree, set) != nullptr);
}

}  // namespace
}  // namespace maior::rules
