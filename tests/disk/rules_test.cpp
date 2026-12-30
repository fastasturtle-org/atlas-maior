#include <catch2/catch_test_macros.hpp>
#include <string>
#include <utility>

#include "rules/matcher.h"
#include "rules/rule_trees.h"
#include "scan/scan.h"
#include "server/scan_tree.h"
#include "support/disk_tree.h"
#include "support/system.h"

namespace maior {
namespace {

// The "projects" preset scanned as a home folder, matched with the built-in rules.
TEST_CASE("the built-in rules find the places of a real project tree", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::DiskTree disk("projects");
  auto scanned = scan(disk.root(), ScanOptions{.threads = 2, .file_mode = true});
  REQUIRE(scanned);
  REQUIRE(scanned->errors.empty());
  const tree::Tree tree = server::tree_from_scan(std::move(*scanned));
  const auto index = rules::match(tree, test::builtin_rules(disk.root().generic_string()));

  const std::pair<std::string_view, std::string_view> expected[] = {
      {"work/web/node_modules", "developer-tools/node-modules"},
      {"work/web/dist", "developer-tools/js-dist"},
      {"work/web/.next", "developer-tools/next-build"},
      {"work/loose/node_modules", ""},
      {"work/gradle-app/build", "developer-tools/gradle-build"},
      {"work/gradle-app/.gradle", "developer-tools/gradle-project-cache"},
      {"work/repo/.git", "developer-tools/git"},
      {"work/py/app/__pycache__", "developer-tools/pycache"},
      {"work/py/.venv", "developer-tools/venv"},
      {"work/tool/target", "developer-tools/cargo-target"},
      {"work/lone/target", ""},
      {"work/mvn/target", "developer-tools/maven-target"},
      {"work/cpp/build/release", "developer-tools/cmake-build"},
      {"Library/Developer/Xcode/DerivedData", "macos/derived-data"},
      {"Library/Caches/com.example.app", "macos/app-cache"},
      {"Library/Caches/Homebrew", "developer-tools/homebrew-cache"},
      {"Library/Caches/pip", "developer-tools/pip-cache"},
      {"Library/Logs/Example", "macos/app-logs"},
      {".Trash", "macos/trash"},
      {".gradle/caches", "developer-tools/gradle-caches"},
      {".npm", "developer-tools/npm-cache"},
      {".m2/repository", "developer-tools/m2-repository"},
      {".cache/uv", "developer-tools/uv-cache"},
      {"Desktop/.DS_Store", "macos/ds-store"},
      {"Documents", ""},
      {"work", ""},
  };
  for (const auto& [place, rule] : expected) {
    INFO(place);
    CHECK(test::rule_of(*index, tree, place) == rule);
  }
}

}  // namespace
}  // namespace maior
