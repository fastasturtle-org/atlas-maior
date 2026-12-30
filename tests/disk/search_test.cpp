#include "query/search.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

#include "scan/scan.h"
#include "server/scan_tree.h"
#include "support/disk_tree.h"

namespace maior {
namespace {

std::vector<std::string> found(const tree::Tree& tree, std::string_view query) {
  std::vector<std::string> paths;
  for (const tree::NodeRef node :
       query::search(tree, query::SearchQuery(query), {.limit = 200}).items) {
    paths.push_back(tree.path(node).substr(tree.path(tree::kRoot).size() + 1));
  }
  std::ranges::sort(paths);
  return paths;
}

TEST_CASE("search on real names finds composed and decomposed spellings alike") {
  const test::DiskTree disk("hostile-names");
  auto scanned = scan(disk.root(), ScanOptions{.file_mode = true});
  REQUIRE(scanned);
  const tree::Tree tree = server::tree_from_scan(std::move(*scanned));

  // The bytes on disk differ: the scan keeps each spelling that the file system keeps (APFS keeps
  // one of the two in "both", ext4 both).
  std::vector<std::string> cafes;
  for (const char* folder : {"both", "nfc", "nfd"}) {
    for (const auto& entry : std::filesystem::directory_iterator(disk.root() / folder)) {
      const std::string name = entry.path().filename().string();
      if (name.starts_with("caf")) cafes.push_back(std::string(folder) + "/" + name);
    }
  }
  std::ranges::sort(cafes);
  REQUIRE(cafes.size() >= 3);
  CHECK(found(tree, "café") == cafes);
  CHECK(found(tree, "café") == cafes);
  CHECK(found(tree, "CAFÉ.TXT") == cafes);
  const std::vector<std::string> yogurts{"nfc/йогурт.txt", "nfd/йогурт.txt"};
  CHECK(found(tree, "ЙОГУРТ") == yogurts);
  CHECK(found(tree, "йог") == yogurts);
  // и is not found inside й.
  CHECK(found(tree, "иог").empty());

  CHECK(found(tree, "кириллица") == std::vector<std::string>{"names/Кириллица файл.txt"});
  CHECK(found(tree, "отчёт 2026") == std::vector<std::string>{"names/Отчёт 2026.pdf"});
  CHECK(found(tree, "📦") == std::vector<std::string>{"names/emoji 📦🚀.png"});
  // Windows does not allow these names: the maker skips them there.
  if (disk.manifest().has("names/line\nbreak.txt")) {
    CHECK(found(tree, "line\nbreak").size() == 1);
    CHECK(found(tree, "onerror") ==
          std::vector<std::string>{"names/<img src=x onerror=alert(1)> & <b>.html"});
  }
  CHECK(found(tree, "папка") == std::vector<std::string>{"dirs/Папка с файлами"});
}

}  // namespace
}  // namespace maior
