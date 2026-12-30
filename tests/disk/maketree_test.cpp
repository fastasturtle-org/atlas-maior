#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <filesystem>

#include "support/disk_tree.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json_value.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

TEST_CASE("every preset makes its tree and the tree goes away") {
  const std::string name(GENERATE(Catch::Generators::from_range(test::preset_names())));
  CAPTURE(name);
  fs::path root;
  {
    const test::DiskTree tree(name, {.files = 300, .depth = 120});
    root = tree.root();
    const test::DiskManifest& manifest = tree.manifest();
    REQUIRE(!manifest.entries.empty());
    for (const test::DiskEntry& entry : manifest.entries) {
      INFO(entry.path);
      CHECK(entry.inode != 0);
      if (entry.shape == test::Shape::dir || !entry.visible) continue;
      // Long paths cannot be checked by name; the maker checked them by descriptor.
      if (tree.path(entry.path).generic_string().size() >= 1024) continue;
      const fs::path path = test::exact_path(tree.path(entry.path));
      if (entry.shape == test::Shape::symlink) {
        CHECK(fs::read_symlink(path).string().size() == entry.logical);
      } else {
        CHECK(fs::file_size(path) == entry.logical);
      }
    }
    const auto json = parse_json(manifest.json());
    REQUIRE(json);
    CHECK(json->find("entries")->array()->size() == manifest.entries.size());
  }
  CHECK_FALSE(fs::exists(root));
}

TEST_CASE("a preset is the same for the same seed") {
  const test::DiskTree a("random", {.seed = 4, .files = 200});
  const test::DiskTree b("random", {.seed = 4, .files = 200});
  const test::DiskTree c("random", {.seed = 5, .files = 200});
  const auto paths = [](const test::DiskTree& tree) {
    std::vector<std::pair<std::string, std::uint64_t>> list;
    for (const auto& e : tree.manifest().entries) list.emplace_back(e.path, e.logical);
    return list;
  };
  CHECK(paths(a) == paths(b));
  CHECK(paths(a) != paths(c));
}

TEST_CASE("the manifest counts a hard link one time and hides what a locked folder holds",
          "[posix]") {
  const test::DiskTree tree("shapes");
  const test::DiskManifest& manifest = tree.manifest();
  CHECK(manifest.at("links/other-name.bin").inode == manifest.at("links/data.bin").inode);
  // ext4 has no copy-on-write copy: the maker skips the clone there.
  const bool cloned = std::ranges::none_of(manifest.skipped, [](const std::string& s) {
    return s.starts_with("clone links/clone.bin");
  });
  if (cloned) CHECK(manifest.at("links/clone.bin").inode != manifest.at("links/data.bin").inode);
  CHECK_FALSE(manifest.at("locked/inside.bin").visible);
  CHECK(manifest.at("locked").visible);
  const auto sparse = manifest.at("sparse/64m.bin");
  CHECK(sparse.logical == 64 * 1024 * 1024);
  CHECK(sparse.allocated < 1024 * 1024);
  const test::DiskTotals links = manifest.totals("links");
  CHECK(links.files == (cloned ? 6 : 5));
  CHECK(links.logical == (cloned ? 2 : 1) * 300 * 1024 + std::string_view("data.bin").size() +
                             std::string_view("../sizes").size() +
                             std::string_view("missing/nowhere").size());
}

TEST_CASE("the file system refusals are listed, not thrown") {
  const test::DiskTree tree("hostile-names");
  const auto& skipped = tree.manifest().skipped;
  const auto has = [&](std::string_view start) {
    return std::ranges::any_of(skipped, [&](const std::string& s) { return s.starts_with(start); });
  };
  CHECK(has("a name of 256 bytes") == true);
  // APFS: one name for both normal forms; invalid UTF-8 refused. Case depends on the volume.
  for (const std::string& reason : skipped) UNSCOPED_INFO(reason);
  CHECK(tree.manifest().has("nfd/café.txt"));
  // Each hostile name is one file: no name has a slash that would make a folder.
  CHECK(tree.manifest().totals("names").dirs == 0);
}

TEST_CASE("remove_tree removes locked folders and paths past PATH_MAX") {
  const test::TempDir t;
  const fs::path root = t.path() / "tree";
  fs::create_directory(root);
  {
    test::DiskTreeMaker maker(root);
    std::string path = "x";
    for (int i = 0; i < 150; ++i) path += "/0123456789";
    maker.file(path + "/f", 10);
    maker.file("locked/a/b", 10);
    maker.lock("locked/a");
    maker.lock("locked");
    (void)std::move(maker).finish();
  }
  test::remove_tree(root);
  CHECK_FALSE(fs::exists(root));
}

}  // namespace
}  // namespace maior
