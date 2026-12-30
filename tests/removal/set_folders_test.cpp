#include "removal/set_folders.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace maior::removal {
namespace {

std::string parent(const std::string& path) {
  const std::size_t slash = path.rfind('/');
  return slash == 0 ? "/" : path.substr(0, slash);
}

bool covers(const SetFolder& line, const std::string& folder) {
  if (line.path == folder) return true;
  if (!line.below) return false;
  return line.path == "/" || folder.starts_with(line.path + "/");
}

// Each place counts in the deepest line that covers its folder; the counts must match the lines.
void check_partition(const std::vector<std::string>& places, const std::vector<SetFolder>& lines,
                     std::size_t limit) {
  REQUIRE(lines.size() <= limit);
  std::map<std::string, std::uint64_t> counted;
  for (const std::string& place : places) {
    const std::string folder = parent(place);
    const SetFolder* best = nullptr;
    for (const SetFolder& line : lines) {
      if (covers(line, folder) && (!best || line.path.size() > best->path.size())) best = &line;
    }
    REQUIRE(best != nullptr);
    ++counted[best->path];
  }
  std::uint64_t sum = 0;
  for (const SetFolder& line : lines) {
    CHECK(counted[line.path] == line.places);
    sum += line.places;
  }
  CHECK(sum == places.size());
}

#if defined(_WIN32)
TEST_CASE("a large Windows question groups folders at their drive root", "[windows]") {
  std::vector<std::string> items;
  for (int i = 0; i < 13; ++i) items.push_back(std::format("E:/folder{}/item", i));
  const auto grouped = group_folders(items, 1);
  REQUIRE(grouped.size() == 1);
  CHECK(grouped.front().path == "E:/");
  CHECK(grouped.front().places == items.size());
  CHECK(grouped.front().below);
  CHECK(with_home("E:/folder0/item", "E:/") == "E:/folder0/item");
}
#endif

TEST_CASE("each folder of the places gets a line, most places first, then by path") {
  const std::vector<std::string> places{"/h/dev/a/build", "/h/dev/a/dist", "/tmp/x",
                                        "/h/dev/b/build", "/h/Library/Caches/c"};
  const auto lines = group_folders(places);
  REQUIRE(lines.size() == 4);
  CHECK(lines[0].path == "/h/dev/a");
  CHECK(lines[0].places == 2);
  CHECK(lines[1].path == "/h/Library/Caches");
  CHECK(lines[2].path == "/h/dev/b");
  CHECK(lines[3].path == "/tmp");
  for (const SetFolder& line : lines) CHECK_FALSE(line.below);
  check_partition(places, lines, kSetDialogFolders);
}

TEST_CASE("past the limit the crowded branch merges and an odd place keeps its own line") {
  std::vector<std::string> places;
  for (int i = 0; i < 12; ++i) {
    places.push_back(std::format("/h/dev/p{:02}/node_modules", i));
    if (i < 6) places.push_back(std::format("/h/dev/p{:02}/dist", i));
  }
  places.push_back("/Volumes/Backup/secret/notes");
  const auto lines = group_folders(places);
  REQUIRE(lines.size() == kSetDialogFolders);
  const auto odd =
      std::ranges::find(lines, std::string("/Volumes/Backup/secret"), &SetFolder::path);
  REQUIRE(odd != lines.end());
  CHECK(odd->places == 1);
  CHECK_FALSE(odd->below);
  const auto merged = std::ranges::find(lines, std::string("/h/dev"), &SetFolder::path);
  REQUIRE(merged != lines.end());
  CHECK(merged->below);
  // The crowded folders (two places each) went into the merged line first.
  CHECK(merged->places == 12);
  check_partition(places, lines, kSetDialogFolders);
}

TEST_CASE("one place per folder in many branches still fits the limit") {
  std::vector<std::string> places;
  for (int i = 0; i < 40; ++i) places.push_back(std::format("/r/b{}/c{}/d/place", i % 5, i));
  const auto lines = group_folders(places);
  check_partition(places, lines, kSetDialogFolders);
}

TEST_CASE("random sets: every place is counted once and the lines stay within the limit") {
  std::mt19937 random(7);
  const std::vector<std::string> names{"a", "b", "c", "dev", "Library", "x"};
  for (int round = 0; round < 300; ++round) {
    std::vector<std::string> places;
    const int count = 1 + static_cast<int>(random() % 60);
    for (int i = 0; i < count; ++i) {
      std::string path = random() % 4 == 0 ? "" : "/Users/me";
      const int depth = 1 + static_cast<int>(random() % 5);
      for (int d = 0; d < depth; ++d) path += "/" + names[random() % names.size()];
      path += std::format("/p{}", i);
      places.push_back(path);
    }
    const std::size_t limit = 1 + (random() % 10);
    check_partition(places, group_folders(places, limit), limit);
  }
}

TEST_CASE("a place directly under the root and the root line") {
  const std::vector<std::string> places{"/a", "/b", "/c/d"};
  check_partition(places, group_folders(places, 1), 1);
  const auto lines = group_folders(places, 1);
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].path == "/");
  CHECK(lines[0].places == 3);
}

TEST_CASE("the home folder is shown as ~") {
  CHECK(with_home("/Users/me/dev", "/Users/me") == "~/dev");
  CHECK(with_home("/Users/me", "/Users/me") == "~");
  CHECK(with_home("/Users/meta/dev", "/Users/me") == "/Users/meta/dev");
  CHECK(with_home("/tmp/x", "/Users/me") == "/tmp/x");
  CHECK(with_home("/tmp/x", "") == "/tmp/x");
}

}  // namespace
}  // namespace maior::removal
