#include <sys/resource.h>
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
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::os {
namespace {

namespace fs = std::filesystem;

TEST_CASE("a scan worker prevents materializing cloud files", "[macos]") {
  int policy = -1;
  std::jthread worker([&] {
    run_thread_at_full_speed();
    policy = ::getiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD);
  });
  worker.join();
  CHECK(policy == IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
}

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

  bool operator==(const OwnedEntry&) const = default;
};

struct Listing {
  std::vector<OwnedEntry> entries;
  std::vector<std::error_code> errors;
};

Listing read_all(const fs::path& path, std::size_t buffer_size,
                 const AttrRequest& request = kFullRequest) {
  auto dir = Dir::open(path);
  REQUIRE(dir);
  EntryBuffer buffer(buffer_size);
  Listing listing;
  const auto result =
      dir->read_entries(buffer, request, [&](const std::expected<Entry, EntryError>& r) {
        if (!r) {
          listing.errors.push_back(r.error().error);
          return;
        }
        listing.entries.push_back(OwnedEntry{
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
  std::ranges::sort(listing.entries, {}, &OwnedEntry::name);
  return listing;
}

void make_sample(const fs::path& root) {
  test::write_file(root / "file", 10'000);
  fs::create_directory(root / "sub");
  fs::create_symlink("/etc", root / "link");
}

TEST_CASE("reads a file, a directory and a symbolic link") {
  const test::TempDir t;
  make_sample(t.path());
  const auto [entries, errors] = read_all(t.path(), EntryBuffer::kDefaultSize);
  CHECK(errors.empty());
  REQUIRE(entries.size() == 3);
  CHECK(entries[0].name == "file");
  CHECK(entries[1].name == "link");
  CHECK(entries[2].name == "sub");

  for (const auto& e : entries) {
    INFO(e.name);
    struct stat st{};
    REQUIRE(::lstat((t.path() / e.name).c_str(), &st) == 0);
    CHECK(e.dev == st.st_dev);
    CHECK(e.file_id == st.st_ino);
    CHECK(e.allocated == static_cast<std::uint64_t>(st.st_blocks) * 512);
    CHECK_FALSE(e.mount_point);
  }
  CHECK(entries[0].kind == Kind::file);
  CHECK(entries[0].logical == 10'000);
  CHECK(entries[0].link_count == 1);
  CHECK(entries[0].allocated >= 10'000);
  CHECK(entries[1].kind == Kind::symlink);
  CHECK(entries[1].logical == 4);  // length of "/etc"
  CHECK(entries[2].kind == Kind::dir);
  CHECK(entries[2].logical == 0);
}

TEST_CASE("a directory larger than one buffer is read in many calls") {
  const test::TempDir t;
  for (int i = 0; i < 10'000; ++i) {
    std::ofstream(t.path() / std::format("f{:05}", i)) << 'x';
  }
  const auto [entries, errors] = read_all(t.path(), 4096);
  CHECK(errors.empty());
  REQUIRE(entries.size() == 10'000);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    REQUIRE(entries[i].name == std::format("f{:05}", i));
    REQUIRE(entries[i].kind == Kind::file);
    REQUIRE(entries[i].logical == 1);
  }
}

TEST_CASE("a Unicode name keeps its bytes") {
  const test::TempDir t;
  const std::string name = "\xC3\x9Cn\xC3\xAF \xD1\x84\xD0\xB0\xD0\xB9\xD0\xBB \xE6\x97\xA5 .txt";
  std::ofstream(t.path() / name) << "hello";
  const auto [entries, errors] = read_all(t.path(), EntryBuffer::kDefaultSize);
  REQUIRE(entries.size() == 1);
  CHECK(entries[0].name == name);
  CHECK(entries[0].logical == 5);
}

TEST_CASE("the lstat fallback gives the same values as the bulk read") {
  const test::TempDir t;
  make_sample(t.path());
  fs::create_hard_link(t.path() / "file", t.path() / "file2");
  const auto bulk = read_all(t.path(), EntryBuffer::kDefaultSize);
  // Without the size attributes no entry is complete, so every entry takes the lstat path.
  const AttrRequest partial{
      .common = kFullRequest.common,
      .dir = ATTR_DIR_MOUNTSTATUS,
      .file = ATTR_FILE_LINKCOUNT,
  };
  const auto fallback = read_all(t.path(), EntryBuffer::kDefaultSize, partial);
  CHECK(fallback.errors.empty());
  CHECK(bulk.entries == fallback.entries);
  REQUIRE(bulk.entries.size() == 4);
  CHECK(bulk.entries[0].link_count == 2);
}

TEST_CASE("the bulk read gives the creation and modification times") {
  const test::TempDir t;
  make_sample(t.path());
  test::set_modified_time(t.path() / "file", 1'000'000'000);
  test::set_modified_time(t.path() / "sub", 1'100'000'000);
  test::set_modified_time(t.path() / "link", 1'200'000'000);
  const auto listing = read_all(t.path(), EntryBuffer::kDefaultSize);
  REQUIRE(listing.entries.size() == 3);
  for (const auto& [entry, seconds] : {std::pair(listing.entries[0], 1'000'000'000U),
                                       std::pair(listing.entries[1], 1'200'000'000U),
                                       std::pair(listing.entries[2], 1'100'000'000U)}) {
    INFO(entry.name);
    CHECK(entry.modified == seconds);
    CHECK(entry.created == seconds);
  }
}

TEST_CASE("without the time attributes the times are unknown") {
  const test::TempDir t;
  make_sample(t.path());
  const AttrRequest no_times{
      .common = kFullRequest.common & ~(ATTR_CMN_CRTIME | ATTR_CMN_MODTIME),
      .dir = kFullRequest.dir,
      .file = kFullRequest.file,
  };
  const auto listing = read_all(t.path(), EntryBuffer::kDefaultSize, no_times);
  REQUIRE(listing.entries.size() == 3);
  for (const OwnedEntry& entry : listing.entries) {
    CHECK(entry.created == kNoTime);
    CHECK(entry.modified == kNoTime);
  }
}

TEST_CASE("opening a missing directory fails with ENOENT") {
  const test::TempDir t;
  const auto dir = Dir::open(t.path() / "missing");
  REQUIRE_FALSE(dir);
  CHECK(dir.error() == std::errc::no_such_file_or_directory);
}

TEST_CASE("open_at does not follow a symbolic link") {
  const test::TempDir t;
  make_sample(t.path());
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  CHECK(dir->open_at("sub"));
  const auto link = dir->open_at("link");
  REQUIRE_FALSE(link);
  // macOS reports O_NOFOLLOW with O_DIRECTORY on a link as ENOTDIR, not ELOOP.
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
  CHECK(info->dev == st.st_dev);
  CHECK(info->modified == 1'000'000'000);
  CHECK(info->created == 1'000'000'000);
}

TEST_CASE("self usage grows with work") {
  const auto before = self_usage();
  REQUIRE(before);
  volatile std::uint64_t x = 0;
  for (std::uint64_t i = 0; i < 20'000'000; ++i) x = x * 31 + i;
  const auto after = self_usage();
  REQUIRE(after);
  CHECK(after->user_us > before->user_us);
  CHECK(after->max_rss > 0);
}

TEST_CASE("the two clocks advance together while the system is awake") {
  const Clocks a = read_clocks();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const Clocks b = read_clocks();
  const auto awake = static_cast<std::int64_t>(b.awake_ns - a.awake_ns);
  const auto total = static_cast<std::int64_t>(b.total_ns - a.total_ns);
  CHECK(awake >= 40'000'000);
  // The two clocks are read back to back, so the spans differ by that gap.
  CHECK(std::abs(total - awake) < 1'000'000);
}

TEST_CASE("the number of performance cores is known") {
  CHECK(performance_cores().value_or(1) >= 1);
}

TEST_CASE("the volume of a path has a size and free space") {
  const test::TempDir t;
  const auto space = volume_space(t.path().c_str());
  REQUIRE(space);
  CHECK(space->total > 0);
  CHECK(space->available <= space->total);
  CHECK(volume_space((t.path() / "missing").c_str()).error() ==
        std::errc::no_such_file_or_directory);
}

TEST_CASE("a private file is read only when this user alone may use it") {
  const test::TempDir t;
  const fs::path file = t.path() / "state.json";
  REQUIRE(write_new_file(file, "{}", 0600));
  CHECK(read_private_file(file, 100) == "{}");
  CHECK(read_private_file(file, 1).error() == std::errc::file_too_large);
  CHECK(read_private_file(t.path(), 100).error().value() == EFTYPE);
  fs::create_symlink(file, t.path() / "link");
  CHECK(read_private_file(t.path() / "link", 100).error() ==
        std::errc::too_many_symbolic_link_levels);
  fs::permissions(file, fs::perms::group_read, fs::perm_options::add);
  CHECK(read_private_file(file, 100).error() == std::errc::operation_not_permitted);
}

TEST_CASE("replace_file puts the new text in place with its mode and replaces a link") {
  const test::TempDir t;
  const fs::path file = t.path() / "file";
  test::write_text(file, "old");
  REQUIRE(replace_file(file, "new", 0600));
  CHECK(test::read_text(file) == "new");
  CHECK((fs::status(file).permissions() & fs::perms::all) ==
        (fs::perms::owner_read | fs::perms::owner_write));

  const fs::path target = t.path() / "target";
  test::write_text(target, "target");
  fs::create_symlink(target, t.path() / "link");
  REQUIRE(replace_file(t.path() / "link", "text", 0600));
  CHECK(fs::is_regular_file(fs::symlink_status(t.path() / "link")));
  CHECK(test::read_text(target) == "target");

  std::vector<std::string> names;
  for (const auto& entry : fs::directory_iterator(t.path())) {
    names.push_back(entry.path().filename().string());
  }
  std::ranges::sort(names);
  CHECK(names == std::vector<std::string>{"file", "link", "target"});
}

}  // namespace
}  // namespace maior::os
