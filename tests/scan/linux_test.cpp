#include <sys/stat.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "scan/os.h"
#include "scan/scan.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::os {
namespace {

namespace fs = std::filesystem;

struct OwnedEntry {
  std::string name;
  Kind kind = Kind::other;
  std::int32_t dev = 0;
  std::uint64_t file_id = 0;
  std::uint32_t link_count = 0;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  bool mount_point = false;
};

std::vector<OwnedEntry> read_all(const fs::path& path, std::size_t buffer_size) {
  auto dir = Dir::open(path);
  REQUIRE(dir);
  EntryBuffer buffer(buffer_size);
  std::vector<OwnedEntry> entries;
  const auto result = dir->read_entries(buffer, [&](const std::expected<Entry, EntryError>& r) {
    REQUIRE(r);
    entries.push_back(OwnedEntry{
        .name = std::string(r->name),
        .kind = r->kind,
        .dev = r->dev,
        .file_id = r->file_id,
        .link_count = r->link_count,
        .allocated = r->allocated,
        .logical = r->logical,
        .created = r->created,
        .modified = r->modified,
        .mount_point = r->mount_point,
    });
  });
  REQUIRE(result);
  std::ranges::sort(entries, {}, &OwnedEntry::name);
  return entries;
}

TEST_CASE("reads a file, a directory, a symbolic link and a hard link") {
  const test::TempDir t;
  test::write_file(t.path() / "file", 10'000);
  fs::create_directory(t.path() / "sub");
  fs::create_symlink("/etc", t.path() / "link");
  fs::create_hard_link(t.path() / "file", t.path() / "twin");
  test::set_modified_time(t.path() / "file", 1'000'000'000);

  const auto entries = read_all(t.path(), EntryBuffer::kDefaultSize);
  REQUIRE(entries.size() == 4);
  CHECK(entries[0].name == "file");
  CHECK(entries[1].name == "link");
  CHECK(entries[2].name == "sub");
  CHECK(entries[3].name == "twin");
  for (const auto& e : entries) {
    INFO(e.name);
    struct stat st{};
    REQUIRE(::lstat((t.path() / e.name).c_str(), &st) == 0);
    CHECK(e.dev == static_cast<std::int32_t>(st.st_dev));
    CHECK(e.file_id == st.st_ino);
    CHECK(e.allocated == static_cast<std::uint64_t>(st.st_blocks) * 512);
    CHECK_FALSE(e.mount_point);
  }
  CHECK(entries[0].kind == Kind::file);
  CHECK(entries[0].logical == 10'000);
  CHECK(entries[0].link_count == 2);
  CHECK(entries[0].modified == 1'000'000'000);
  CHECK(entries[0].file_id == entries[3].file_id);
  CHECK(entries[1].kind == Kind::symlink);
  CHECK(entries[1].logical == 4);
  CHECK(entries[2].kind == Kind::dir);
  CHECK(entries[2].logical == 0);
  CHECK(entries[2].link_count == 1);
}

TEST_CASE("a directory larger than one buffer is read in many calls") {
  const test::TempDir t;
  for (int i = 0; i < 5'000; ++i) {
    std::ofstream(t.path() / std::format("f{:05}", i)) << 'x';
  }
  const auto entries = read_all(t.path(), 4096);
  REQUIRE(entries.size() == 5'000);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    REQUIRE(entries[i].name == std::format("f{:05}", i));
    REQUIRE(entries[i].logical == 1);
  }
}

TEST_CASE("a mount root is marked as a mount point") {
  if (!fs::is_directory("/proc/self")) SKIP("no /proc");
  const auto entries = read_all("/", EntryBuffer::kDefaultSize);
  const auto proc = std::ranges::find(entries, std::string("proc"), &OwnedEntry::name);
  REQUIRE(proc != entries.end());
  CHECK(proc->mount_point);
  const auto nodes = volume_nodes("/proc/self");
  REQUIRE(nodes);
  CHECK(nodes->mount_point == "/proc");
}

TEST_CASE("a scan does not enter other file systems and lists them") {
  if (!fs::is_directory("/dev/shm")) SKIP("no /dev/shm");
  const auto result = scan("/dev", ScanOptions{.threads = 2});
  REQUIRE(result);
  CHECK(std::ranges::contains(result->skipped_mounts, fs::path("/dev/shm"), &SkippedMount::path));
  for (const auto& error : result->errors)
    CHECK_FALSE(error.path.native().starts_with("/dev/shm/"));
}

TEST_CASE("open_at does not follow a symbolic link") {
  const test::TempDir t;
  fs::create_directory(t.path() / "sub");
  fs::create_symlink(t.path() / "sub", t.path() / "link");
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  CHECK(dir->open_at("sub"));
  const auto link = dir->open_at("link");
  REQUIRE_FALSE(link);
  CHECK(link.error() == std::errc::not_a_directory);
}

TEST_CASE("info gives the device and the times of the directory") {
  const test::TempDir t;
  test::set_modified_time(t.path(), 1'000'000'000);
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  const auto info = dir->info();
  REQUIRE(info);
  struct stat st{};
  REQUIRE(::stat(t.path().c_str(), &st) == 0);
  CHECK(info->dev == static_cast<std::int32_t>(st.st_dev));
  CHECK(info->file_id == st.st_ino);
  CHECK(info->modified == 1'000'000'000);
}

TEST_CASE("self usage grows with work") {
  const auto before = self_usage();
  REQUIRE(before);
  volatile std::uint64_t x = 0;
  for (std::uint64_t i = 0; i < 20'000'000; ++i) x = x * 31 + i;
  const auto after = self_usage();
  REQUIRE(after);
  CHECK(after->user_us > before->user_us);
  CHECK(after->max_rss > 1024 * 1024);
}

TEST_CASE("the two clocks advance together while the system is awake") {
  const Clocks a = read_clocks();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const Clocks b = read_clocks();
  const auto awake = static_cast<std::int64_t>(b.awake_ns - a.awake_ns);
  const auto total = static_cast<std::int64_t>(b.total_ns - a.total_ns);
  CHECK(awake >= 40'000'000);
  CHECK(std::abs(total - awake) < 1'000'000);
}

TEST_CASE("the volume of a path has a size and free space") {
  const test::TempDir t;
  const auto space = volume_space(t.path().c_str());
  REQUIRE(space);
  CHECK(space->total > 0);
  CHECK(space->available <= space->total);
}

TEST_CASE("a private file that is not a regular file is refused") {
  const test::TempDir t;
  CHECK(read_private_file(t.path(), 100).error() == std::errc::invalid_argument);
}

TEST_CASE("Linux has no reveal and no confirmation dialog") {
  CHECK_FALSE(kFeatures.reveal);
  CHECK_FALSE(kFeatures.confirm_dialog);
  CHECK_FALSE(kFeatures.runner);
  CHECK_FALSE(reveal_path("/"));
  CHECK(show_alert(Alert{}, {}) == AlertAnswer::cancel);
}

}  // namespace
}  // namespace maior::os
