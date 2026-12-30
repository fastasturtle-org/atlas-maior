#include "scan/scan.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <map>
#include <string>

#include "support/disk_tree.h"
#include "util/unix_time.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

std::string below_root(const fs::path& path, const fs::path& root) {
  return path.generic_string().substr(root.generic_string().size() + 1);
}

// Each file record of a file-mode scan by its path below the root.
std::map<std::string, FileRecord> files_by_path(const ScanResult& result, const fs::path& root) {
  std::map<std::string, FileRecord> files;
  for (const FileChunk& chunk : *result.files) {
    for (const FileRecord& record : chunk.records) {
      const fs::path folder = result.dir_path(record.parent);
      const std::string below = folder == root ? "" : below_root(folder, root) + "/";
      files.emplace(below + std::string(chunk.name(record)), record);
    }
  }
  return files;
}

void check_totals(const Totals& scanned, const test::DiskTotals& expected) {
  CHECK(scanned.files == expected.files);
  CHECK(scanned.dirs == expected.dirs);
  CHECK(scanned.logical == expected.logical);
  CHECK(scanned.allocated == expected.allocated);
}

TEST_CASE("a scan finds what the manifest lists, in both modes") {
  const auto [preset, options] =
      GENERATE(std::pair<std::string_view, test::PresetOptions>{"tiny", {}},
               std::pair<std::string_view, test::PresetOptions>{"shapes", {}},
               std::pair<std::string_view, test::PresetOptions>{"hostile-names", {}},
               std::pair<std::string_view, test::PresetOptions>{"links", {}},
               std::pair<std::string_view, test::PresetOptions>{"times", {}},
               std::pair<std::string_view, test::PresetOptions>{"deep", {}},
               std::pair<std::string_view, test::PresetOptions>{"projects", {}},
               std::pair<std::string_view, test::PresetOptions>{"wide", {.files = 5000}},
               std::pair<std::string_view, test::PresetOptions>{"random", {.seed = 3}});
  CAPTURE(preset);
  const test::DiskTree tree(preset, options);
  for (const bool file_mode : {false, true}) {
    CAPTURE(file_mode);
    const auto res = scan(tree.root(), ScanOptions{.threads = 4, .file_mode = file_mode});
    REQUIRE(res);
    check_totals(res->root().total, tree.manifest().totals());
    const bool locked = !tree.manifest().tagged("hidden").empty();
    CHECK(res->errors.size() == (locked ? 1U : 0U));
    if (file_mode) CHECK(res->file_count() == tree.manifest().totals().files);
  }
}

// [posix]: a folder locked by its mode.
TEST_CASE("a locked folder is one error, counted itself, its content not", "[posix]") {
  const test::DiskTree tree("shapes");
  const auto res = scan(tree.root(), ScanOptions{});
  REQUIRE(res);
  REQUIRE(res->errors.size() == 1);
  CHECK(res->errors[0].path == tree.path("locked"));
  CHECK(res->errors[0].kind == ErrorKind::read_dir);
  CHECK(res->errors[0].error == std::errc::permission_denied);
}

TEST_CASE("each subfolder has the totals of the manifest") {
  const test::DiskTree tree("projects");
  const auto res = scan(tree.root(), ScanOptions{.threads = 4});
  REQUIRE(res);
  for (std::uint32_t id = 1; id < res->dirs.size(); ++id) {
    const std::string below = below_root(res->dir_path(id), tree.root());
    INFO(below);
    check_totals(res->dirs[id].total, tree.manifest().totals(below));
  }
}

TEST_CASE("every name keeps its bytes, also the hostile ones") {
  const test::DiskTree tree("hostile-names");
  const auto res = scan(tree.root(), ScanOptions{.file_mode = true});
  REQUIRE(res);
  const auto files = files_by_path(*res, tree.root());
  for (const test::DiskEntry& entry : tree.manifest().entries) {
    if (entry.shape == test::Shape::dir) continue;
    INFO(entry.path);
    const auto found = files.find(entry.path);
    REQUIRE(found != files.end());
    CHECK(found->second.logical == entry.logical);
  }
  CHECK(files.size() == tree.manifest().totals().files);
}

TEST_CASE("file times are cut to 32 bits, before 1970 to 0") {
  const test::DiskTree tree("times");
  const auto res = scan(tree.root(), ScanOptions{.file_mode = true});
  REQUIRE(res);
  const auto files = files_by_path(*res, tree.root());
  for (const test::DiskEntry& entry : tree.manifest().entries) {
    if (entry.shape != test::Shape::file || !entry.modified) continue;
    INFO(entry.path << " " << *entry.modified);
    CHECK(files.at(entry.path).modified == to_unix_time(*entry.modified));
  }
  for (std::uint32_t id = 1; id < res->dirs.size(); ++id) {
    const std::string below = below_root(res->dir_path(id), tree.root());
    const auto& made = tree.manifest().at(below);
    if (!made.modified) continue;
    INFO(below);
    CHECK(res->dirs[id].modified == to_unix_time(*made.modified));
  }
}

TEST_CASE("a chain past PATH_MAX is scanned to the bottom") {
  const test::DiskTree tree("deep", {.depth = 300});
  const auto bottom = tree.manifest().tagged("bottom");
  REQUIRE(bottom.size() == 1);
  REQUIRE(tree.path(bottom[0]->path).generic_string().size() > 1024);
  const auto res = scan(tree.root(), ScanOptions{.threads = 2, .file_mode = true});
  REQUIRE(res);
  CHECK(res->errors.empty());
  CHECK(files_by_path(*res, tree.root()).contains(bottom[0]->path));
}

TEST_CASE("links are not followed and a hard link counts at its first path") {
  const test::DiskTree tree("links");
  const auto res = scan(tree.root(), ScanOptions{.threads = 4, .file_mode = true});
  REQUIRE(res);
  const auto files = files_by_path(*res, tree.root());
  CHECK(files.at("data/big-same-folder.bin").logical == 1024 * 1024);
  CHECK(files.at("data/big.bin").logical == 0);
  CHECK(files.at("other/big-link.bin").logical == 0);
  // A file system without copy-on-write copies (ext4) has no clone.
  if (const auto clone = files.find("clones/big-clone.bin"); clone != files.end()) {
    CHECK(clone->second.logical == 1024 * 1024);
    const auto bytes = tree.manifest().at("data/big.bin").allocated;
    CHECK(clone->second.allocated == bytes / 2);
    CHECK(files.at("data/big-same-folder.bin").allocated == bytes / 2);
    CHECK(files.at("other/big-link.bin").allocated == 0);
    CHECK(res->shared_clones);
    const auto alone = scan(tree.path("clones"), ScanOptions{.file_mode = true});
    REQUIRE(alone);
    CHECK_FALSE(alone->shared_clones);
    CHECK(alone->files->front().records.front().allocated == bytes);
  }
#ifndef _WIN32
  CHECK(files.at("sym/to-root").logical == 1);
  CHECK(files.at("sym/long-target").logical == 1000);
#endif
}

}  // namespace
}  // namespace maior
