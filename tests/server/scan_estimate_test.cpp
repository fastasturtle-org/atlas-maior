#include "server/scan_estimate.h"

#include <algorithm>
#include <array>
#include <barrier>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <format>
#include <map>
#include <string>
#include <thread>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using api::ExpectedItems;
using api::ExpectedSource;

constexpr auto kPrivateFile = fs::perms::owner_read | fs::perms::owner_write;

SavedScan saved(std::string root, std::uint64_t files = 10, std::uint64_t dirs = 2) {
  return SavedScan{.root = std::move(root),
                   .files = files,
                   .dirs = dirs,
                   .allocated = 4096,
                   .finished_unix_ms = 1'700'000'000'000};
}

TEST_CASE("a saved scan comes back after a new start, in a private file and directory") {
  const test::TempDir t;
  const fs::path file = t.path() / "state/maior/scans.json";
  CHECK(load_saved_scans(file).empty());
  REQUIRE(save_scan(file, saved("/Users/x")));
  CHECK(test::has_mode(file, kPrivateFile));
  CHECK(test::has_mode(t.path() / "state", fs::perms::owner_all));
  CHECK(test::has_mode(t.path() / "state/maior", fs::perms::owner_all));
  CHECK(load_saved_scans(file) == std::vector{saved("/Users/x")});

  REQUIRE(save_scan(file, saved("/Volumes/Disk", 5, 1)));
  REQUIRE(save_scan(file, saved("/Users/x", 20, 3)));
  CHECK(load_saved_scans(file) ==
        std::vector{saved("/Users/x", 20, 3), saved("/Volumes/Disk", 5, 1)});
  CHECK(test::has_mode(file, kPrivateFile));
}

TEST_CASE("parallel scan estimates retain every distinct root", "[threads]") {
  const test::TempDir t;
  const fs::path file = t.path() / "estimates/scans.json";
  constexpr std::size_t count = 8;
  std::barrier start(count);
  std::array<bool, count> success{};
  {
    std::array<std::jthread, count> writers;
    for (std::size_t i = 0; i < count; ++i) {
      writers[i] = std::jthread([&, i] {
        start.arrive_and_wait();
        success[i] = save_scan(file, saved(std::format("/parallel/{}", i))).has_value();
      });
    }
  }
  const auto scans = load_saved_scans(file);
  REQUIRE(scans.size() == count);
  for (std::size_t i = 0; i < count; ++i) {
    CHECK(success[i]);
    CHECK(std::ranges::contains(scans, saved(std::format("/parallel/{}", i))));
  }
}

TEST_CASE("the file keeps the 50 newest roots") {
  const test::TempDir t;
  const fs::path file = t.path() / "scans.json";
  for (int i = 0; i < 55; ++i) REQUIRE(save_scan(file, saved(std::format("/r{}", i))));
  const auto scans = load_saved_scans(file);
  REQUIRE(scans.size() == kMaxSavedScans);
  CHECK(scans.front().root == "/r54");
  CHECK(scans.back().root == "/r5");
}

TEST_CASE("a broken file is not used, and the next save replaces it") {
  const test::TempDir t;
  const fs::path file = t.path() / "scans.json";
  for (
      const std::string text :
      {"", "{", "[]", R"({"format":2,"scans":[]})", R"({"format":1})",
       R"({"format":1,"scans":[{"root":"/a","files":1}]})",
       R"({"format":1,"scans":[{"root":"a","files":1,"dirs":1,"allocated":1,"finished_unix_ms":1}]})",
       R"({"format":1,"scans":[{"root":"/a","files":-1,"dirs":1,"allocated":1,"finished_unix_ms":1}]})"}) {
    test::write_text(file, text);
    fs::permissions(file, kPrivateFile);
    CHECK(load_saved_scans(file).empty());
  }
  REQUIRE(save_scan(file, saved("/a")));
  CHECK(load_saved_scans(file) == std::vector{saved("/a")});
}

TEST_CASE("a file open to other users, or a link, is not trusted", "[posix]") {
  const test::TempDir t;
  const fs::path file = t.path() / "scans.json";
  REQUIRE(save_scan(file, saved("/a")));
  fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read |
                            fs::perms::others_read);
  CHECK(load_saved_scans(file).empty());
  REQUIRE(save_scan(file, saved("/b")));
  CHECK(test::has_mode(file, kPrivateFile));
  CHECK(load_saved_scans(file) == std::vector{saved("/b")});

  // A link to a good file: not read, and the save replaces the link, never the file it points to.
  const fs::path target = t.path() / "elsewhere.json";
  fs::rename(file, target);
  const std::string before = test::read_text(target);
  fs::create_symlink(target, file);
  CHECK(load_saved_scans(file).empty());
  REQUIRE(save_scan(file, saved("/c")));
  CHECK_FALSE(fs::is_symlink(fs::symlink_status(file)));
  CHECK(load_saved_scans(file) == std::vector{saved("/c")});
  CHECK(test::read_text(target) == before);
}

TEST_CASE("a directory that is a link or a file is refused") {
  const test::TempDir t;
  fs::create_directory(t.path() / "real");
  fs::create_directory_symlink(t.path() / "real", t.path() / "link");
  CHECK_FALSE(save_scan(t.path() / "link/scans.json", saved("/a")));
  CHECK_FALSE(fs::exists(t.path() / "real/scans.json"));
  test::write_text(t.path() / "plain", "x");
  CHECK_FALSE(save_scan(t.path() / "plain/scans.json", saved("/a")));
}

TEST_CASE("the default file is in the state directory of the home") {
  const auto file = default_saved_scans_file();
  REQUIRE(file);
  CHECK(file->filename() == "scans.json");
  CHECK(file->parent_path().generic_string().ends_with("/.local/state/maior"));
}

// Mount points and used nodes of a made-up machine.
NodeProbe probe_of(std::map<std::string, os::VolumeNodes> volumes) {
  return [volumes = std::move(volumes)](const std::string& path) -> std::optional<os::VolumeNodes> {
    const auto found = volumes.find(path);
    if (found == volumes.end()) return std::nullopt;
    return found->second;
  };
}

const NodeProbe kMac = probe_of({
    {"/", {.mount_point = "/", .used = 458'732}},
    {"/System/Volumes/Data", {.mount_point = "/System/Volumes/Data", .used = 13'214'978}},
    {"/Users/x", {.mount_point = "/System/Volumes/Data", .used = 13'214'978}},
    {"/Volumes/Disk", {.mount_point = "/Volumes/Disk", .used = 1'000}},
});

TEST_CASE("the saved scan of the root comes first") {
  CHECK(expected_items("/Users/x", saved("/Users/x", 100, 7), kMac) ==
        ExpectedItems{.items = 107, .source = ExpectedSource::last_scan});
  CHECK(expected_items("/", saved("/", 100, 7), kMac) ==
        ExpectedItems{.items = 107, .source = ExpectedSource::last_scan});
}

TEST_CASE("the used nodes count only for the root of a volume") {
  CHECK(expected_items("/Volumes/Disk", std::nullopt, kMac) ==
        ExpectedItems{.items = 1'000, .source = ExpectedSource::volume});
  CHECK(expected_items("/System/Volumes/Data", std::nullopt, kMac) ==
        ExpectedItems{.items = 13'214'978, .source = ExpectedSource::volume});
  CHECK_FALSE(expected_items("/Users/x", std::nullopt, kMac));
  CHECK_FALSE(expected_items("/Users/x", saved("/Users/y"), kMac));
  CHECK_FALSE(expected_items("/nowhere", std::nullopt, kMac));
  CHECK_FALSE(expected_items("/Volumes/Disk", std::nullopt, nullptr));
}

TEST_CASE("the root of the system adds the data volume") {
  CHECK(expected_items("/", std::nullopt, kMac) ==
        ExpectedItems{.items = 13'673'710, .source = ExpectedSource::volume});
  // No separate data volume (an older system): "/" alone.
  const NodeProbe one = probe_of({
      {"/", {.mount_point = "/", .used = 500}},
      {"/System/Volumes/Data", {.mount_point = "/", .used = 500}},
  });
  CHECK(expected_items("/", std::nullopt, one) ==
        ExpectedItems{.items = 500, .source = ExpectedSource::volume});
  const NodeProbe empty = probe_of({{"/", {.mount_point = "/", .used = 0}}});
  CHECK_FALSE(expected_items("/", std::nullopt, empty));
}

// [posix]: Windows has no count of the used nodes of a volume.
TEST_CASE("the probe of this machine names the mount point", "[posix]") {
  const auto root = volume_nodes_of("/");
  REQUIRE(root);
  CHECK(root->mount_point == "/");
  CHECK(root->used > 0);
}

}  // namespace
}  // namespace maior::server
