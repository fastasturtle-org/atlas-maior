// clang-format off
#include "scan/windows_util.h"
#include <sddl.h>
// clang-format on

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "scan/os.h"
#include "scan/scan.h"
#include "scan/windows_alert.h"
#include "scan/windows_drive_review.h"
#include "scan/windows_links.h"
#include "support/files.h"
#include "support/find_dir.h"
#include "support/temp_dir.h"

namespace maior::os {
namespace {

namespace fs = std::filesystem;

TEST_CASE("link candidates with missing IDs or a different device stay separate") {
  ScanResult result;
  result.dirs.push_back({.name = Name(""), .identity = {1, 9}});
  result.dirs.push_back({.parent = 0, .name = Name("a"), .identity = {2, 10}});
  win::LinkIndex ids;
  const auto add = [&](std::uint64_t id, std::uint32_t parent, std::string_view name) {
    ids.count(result.dirs[parent].own, parent, 12, 10);
    ids.summary(id, parent, name, 12, 10);
  };
  add(0, 0, "empty-id");
  add(0, 0, "second");
  add(UINT64_MAX, 0, "unavailable");
  add(UINT64_MAX, 0, "another unavailable");
  add(77, 0, "cross");
  add(77 + (1ULL << 48), 0, "generation");
  add(77 + (1ULL << 48), 0, "second name in generation");
  ids.end_folder();
  add(77, 1, "other-volume");
  add(77, 1, "other-volume-again");
  ids.end_folder();
  REQUIRE(ids.collect({}));
  REQUIRE(ids.resolve(result, {}));
  CHECK(result.dirs.front().own.allocated == 72);
  CHECK(result.dirs.back().own.allocated == 12);
}

TEST_CASE("file and summary mode agree when a size conflict cannot be reopened") {
  for (const bool files : {false, true}) {
    ScanResult result;
    result.dirs.push_back({.name = Name(""), .identity = {1, 9}});
    win::LinkIndex ids;
    if (files) {
      result.files.emplace();
      result.files->emplace_back();
      ids.new_chunk(3);
    }
    for (const auto& [name, bytes] : std::array<std::pair<std::string_view, std::uint64_t>, 3>{
             {{"x", 4}, {"a", 2}, {"m", 8}}}) {
      ids.count(result.dirs.front().own, 0, bytes, bytes);
      if (files) {
        ids.add(42);
        auto& chunk = result.files->front();
        chunk.records.push_back({.allocated = bytes,
                                 .logical = bytes,
                                 .name_offset = static_cast<std::uint32_t>(chunk.names.size())});
        chunk.names.append(name);
        chunk.names.push_back('\0');
      } else
        ids.summary(42, 0, name, bytes, bytes);
    }
    if (!files) ids.end_folder();
    REQUIRE(ids.collect({}));
    REQUIRE(ids.resolve(result, {}));
    CHECK(result.root().own.allocated == 8);
    CHECK(result.root().own.logical == 8);
    if (files) CHECK(result.files->front().records[1].logical == 8);
  }
}

TEST_CASE("a fresh size check also corrects the times of every Windows hard link") {
  const test::TempDir tmp;
  const auto root = fs::canonical(tmp.path());
  test::write_file(root / "z", 4097);
  fs::create_hard_link(root / "z", root / "a");
  auto dir = Dir::open(root);
  REQUIRE(dir);
  const auto info = dir->info();
  const auto actual = dir->stat_at("z");
  REQUIRE(info);
  REQUIRE(actual);
  ScanResult result;
  result.dirs.push_back(
      {.name = Name(root.generic_string()), .identity = {info->dev, info->file_id}});
  result.files.emplace();
  auto& chunk = result.files->emplace_back();
  win::LinkIndex ids;
  ids.new_chunk(2);
  for (const auto name : {"z", "a"}) {
    const auto bytes = chunk.records.empty() ? 256u : 512u;
    ids.count(result.dirs.front().own, 0, bytes, bytes);
    ids.add(actual->file_id);
    chunk.records.push_back({.allocated = bytes,
                             .logical = bytes,
                             .name_offset = static_cast<std::uint32_t>(chunk.names.size()),
                             .created = 1,
                             .modified = 2});
    chunk.names.append(name);
    chunk.names.push_back('\0');
  }
  REQUIRE(ids.collect({}));
  REQUIRE(ids.resolve(result, {}));
  CHECK(chunk.records[0].logical == 0);
  CHECK(chunk.records[1].logical == 4097);
  REQUIRE(chunk.hard_links.size() == 2);
  for (const auto& link : chunk.hard_links) {
    const auto& file = chunk.records[link.record];
    CHECK(file.modified == actual->modified);
    CHECK(file.created == actual->created);
    CHECK(link.logical == 4097);
  }
}

struct OwnedEntry {
  std::string name;
  Kind kind = Kind::other;
  std::int32_t dev = 0;
  std::uint64_t file_id = 0;
  std::uint32_t link_count = 0;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  UnixTime modified = kNoTime;
  bool mount_point = false;
};

std::vector<OwnedEntry> list(const fs::path& path, std::size_t buffer_size) {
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
        .modified = r->modified,
        .mount_point = r->mount_point,
    });
  });
  REQUIRE(result);
  std::ranges::sort(entries, {}, &OwnedEntry::name);
  return entries;
}

// mklink /J needs no rights beyond those of the user, unlike a symbolic link.
void make_junction(const fs::path& link, const fs::path& target) {
  const auto made =
      test::run_command(std::format("mklink /J {} {}", test::quoted(link), test::quoted(target)));
  INFO(made.out << made.err);
  REQUIRE(made.exit_code == 0);
}

TEST_CASE("reads a file and a folder with sizes, times and the file id") {
  const test::TempDir t;
  test::write_file(t.path() / "file", 10'000);
  fs::create_directory(t.path() / "sub");
  test::set_modified_time(t.path() / "file", 1'000'000'000);

  const auto entries = list(t.path(), EntryBuffer::kDefaultSize);
  REQUIRE(entries.size() == 2);
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  for (const auto& e : entries) {
    INFO(e.name);
    const auto single = dir->stat_at(e.name);
    REQUIRE(single);
    CHECK(e.dev == single->dev);
    CHECK(e.file_id == single->file_id);
    CHECK(e.file_id != 0);
    CHECK(e.allocated == single->allocated);
    CHECK_FALSE(e.mount_point);
  }
  CHECK(entries[0].name == "file");
  CHECK(entries[0].kind == Kind::file);
  CHECK(entries[0].logical == 10'000);
  CHECK(entries[0].allocated >= 10'000);
  CHECK(entries[0].link_count == 1);
  CHECK(entries[0].modified == 1'000'000'000);
  CHECK(entries[1].name == "sub");
  CHECK(entries[1].kind == Kind::dir);
  CHECK(entries[1].logical == 0);
}

TEST_CASE("a directory larger than one buffer is read in many calls") {
  const test::TempDir t;
  for (int i = 0; i < 5'000; ++i) {
    std::ofstream(t.path() / std::format("f{:05}", i)) << 'x';
  }
  const auto entries = list(t.path(), 4096);
  REQUIRE(entries.size() == 5'000);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    REQUIRE(entries[i].name == std::format("f{:05}", i));
    REQUIRE(entries[i].logical == 1);
  }
}

TEST_CASE("names that are not ASCII come back as UTF-8") {
  const test::TempDir t;
  const std::string names[] = {"café.txt", "Привет", "日本語のファイル", "emoji 😀.bin"};
  for (const std::string& name : names) test::write_file(t.path() / fs::path(name), 3);
  const auto entries = list(t.path(), EntryBuffer::kDefaultSize);
  REQUIRE(entries.size() == std::size(names));
  for (const std::string& name : names) {
    CHECK(std::ranges::contains(entries, name, &OwnedEntry::name));
  }
  const auto result = scan(t.path(), ScanOptions{.threads = 2});
  REQUIRE(result);
  CHECK(result->root().total.files == std::size(names));
  CHECK(result->errors.empty());
}

TEST_CASE("a Windows scan counts a linked build output at its first visible path") {
  const test::TempDir t;
  const auto root = t.path() / "build";
  const auto folder = root / "bazel-out";
  const auto output = root / "bazel-out.zip";
  const auto copy = folder / "copy.bin";
  constexpr std::uint64_t size = 64'001;
  test::write_file(output, size);
  test::write_file(copy, size);
  fs::create_hard_link(output, t.path() / "a-outside");
  fs::create_hard_link(output, folder / "a.bin");
  fs::create_hard_link(output, folder / "Z.bin");

  const auto bytes = test::allocated_bytes(output);
  const auto copy_bytes = test::allocated_bytes(copy);
  const auto root_bytes = test::allocated_bytes(root);
  REQUIRE(bytes > 0);
  REQUIRE(copy_bytes > 0);
  using Sizes = std::pair<std::uint64_t, std::uint64_t>;
  const std::map<fs::path, Sizes> expected{{output, {0, 0}},
                                           {folder / "a.bin", {0, 0}},
                                           {folder / "Z.bin", {bytes, size}},
                                           {copy, {copy_bytes, size}}};
  for (const auto threads : {1u, 4u}) {
    for (const bool files : {false, true}) {
      CAPTURE(threads, files);
      const auto result = scan(root, ScanOptions{.threads = threads, .file_mode = files});
      REQUIRE(result);
      CHECK(result->errors.empty());
      const auto child = test::find_dir(*result, folder);
      REQUIRE(child);
      CHECK(result->root().own == Totals{root_bytes, 0, 1, 1});
      CHECK(result->dirs[*child].own == Totals{bytes + copy_bytes, size * 2, 3, 0});
      CHECK(result->dirs[*child].total == result->dirs[*child].own);
      CHECK(result->root().total == Totals{root_bytes + bytes + copy_bytes, size * 2, 4, 1});
      REQUIRE(result->files.has_value() == files);
      if (!files) continue;
      std::map<fs::path, Sizes> actual;
      for (const auto& chunk : *result->files) {
        for (const auto& record : chunk.records) {
          const auto path = result->dir_path(record.parent) / chunk.name(record);
          CHECK(actual.emplace(path, Sizes{record.allocated, record.logical}).second);
        }
      }
      CHECK(actual == expected);
    }
  }
}

TEST_CASE("a stale Windows directory entry does not set the size of a linked file") {
  const test::TempDir t;
  const auto first = t.path() / "a";
  const auto writer = t.path() / "z";
  test::write_file(writer, 8192);
  fs::create_hard_link(writer, first);
  const auto original = identity_of(writer.generic_string());
  REQUIRE(original);
  for (const auto size : {128'001u, 4097u}) {
    // NTFS can cache the old sizes under the name that was not written.
    test::write_file(writer, size);
    REQUIRE(identity_of(first.generic_string()) == original);
    REQUIRE(identity_of(writer.generic_string()) == original);
    const auto bytes = test::allocated_bytes(first);
    REQUIRE(fs::file_size(writer) == size);
    for (const bool files : {false, true}) {
      CAPTURE(size, files);
      const auto result = scan(t.path(), ScanOptions{.threads = 2, .file_mode = files});
      REQUIRE(result);
      CHECK(result->errors.empty());
      CHECK(result->root().total == Totals{test::allocated_bytes(t.path()) + bytes, size, 2, 0});
      if (files) {
        const auto largest = result->largest_files(2);
        REQUIRE(largest.size() == 2);
        CHECK(largest[0] == FileInfo{first, bytes});
        CHECK(largest[1] == FileInfo{writer, 0});
      }
    }
  }
}

TEST_CASE("a junction is a link: listed, never followed") {
  const test::TempDir t;
  const fs::path outside = t.path() / "outside";
  test::write_file(outside / "big.bin", 100'000);
  const fs::path tree = t.path() / "tree";
  test::write_file(tree / "small.bin", 10);
  make_junction(tree / "jump", outside);

  const auto entries = list(tree, EntryBuffer::kDefaultSize);
  REQUIRE(entries.size() == 2);
  CHECK(entries[0].name == "jump");
  CHECK(entries[0].kind == Kind::symlink);

  const auto dir = Dir::open(tree);
  REQUIRE(dir);
  const auto opened = dir->open_at("jump");
  REQUIRE_FALSE(opened);
  CHECK(opened.error() == std::errc::not_a_directory);
  const auto single = dir->stat_at("jump");
  REQUIRE(single);
  CHECK(single->kind == Kind::symlink);

  for (const bool file_mode : {false, true}) {
    const auto result = scan(tree, ScanOptions{.threads = 2, .file_mode = file_mode});
    REQUIRE(result);
    CHECK(result->root().total.files == 2);
    CHECK(result->root().total.dirs == 0);
    CHECK(result->root().total.logical < 1'000);
    CHECK(result->errors.empty());
  }
  // The root itself may be a link to the tree.
  const auto through = scan(tree / "jump", ScanOptions{.threads = 2});
  REQUIRE(through);
  CHECK(through->root().total.logical == 100'000);
}

TEST_CASE("a chain past MAX_PATH is scanned to the bottom") {
  const test::TempDir t;
  // CreateDirectoryW takes a long path only with the \\?\ form.
  const std::wstring long_root = LR"(\\?\)" + fs::absolute(t.path()).native();
  std::wstring current = long_root;
  for (int i = 0; i < 40; ++i) {
    current += L"\\folder-0123456789";
    REQUIRE(fs::create_directory(fs::path(current)));
  }
  REQUIRE(current.size() > 600);
  {
    std::ofstream out(fs::path(current + L"\\leaf.bin"), std::ios::binary);
    out << "12345";
  }
  for (const bool file_mode : {false, true}) {
    const auto result = scan(t.path(), ScanOptions{.threads = 2, .file_mode = file_mode});
    REQUIRE(result);
    CHECK(result->errors.empty());
    CHECK(result->root().total.dirs == 40);
    CHECK(result->root().total.files == 1);
    CHECK(result->root().total.logical == 5);
  }
}

TEST_CASE("info gives the device and the times of the directory") {
  const test::TempDir t;
  test::set_modified_time(t.path(), 1'000'000'000);
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  const auto info = dir->info();
  REQUIRE(info);
  CHECK(info->dev != 0);
  CHECK(info->file_id != 0);
  CHECK(info->modified == 1'000'000'000);
  const auto identity = identity_of(t.path().generic_string());
  REQUIRE(identity);
  CHECK(identity->dev == info->dev);
  CHECK(identity->file_id == info->file_id);
}

TEST_CASE("a file is not a directory") {
  const test::TempDir t;
  test::write_file(t.path() / "file", 1);
  const auto dir = Dir::open(t.path() / "file");
  REQUIRE_FALSE(dir);
  CHECK(dir.error() == std::errc::not_a_directory);
  CHECK(Dir::open(t.path() / "missing").error() == std::errc::no_such_file_or_directory);
}

TEST_CASE("remove_at removes a file and an empty folder, and a junction but not its target") {
  const test::TempDir t;
  test::write_file(t.path() / "file", 1);
  fs::create_directory(t.path() / "empty");
  test::write_file(t.path() / "target/kept.bin", 1);
  make_junction(t.path() / "jump", t.path() / "target");
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  CHECK(dir->remove_at("file", true).error() == std::errc::not_a_directory);
  CHECK(dir->remove_at("empty", false).error() == std::errc::operation_not_permitted);
  REQUIRE(dir->remove_at("file", false));
  REQUIRE(dir->remove_at("empty", true));
  REQUIRE(dir->remove_at("jump", false));
  CHECK_FALSE(fs::exists(t.path() / "file"));
  CHECK_FALSE(fs::exists(t.path() / "empty"));
  CHECK_FALSE(fs::exists(fs::symlink_status(t.path() / "jump")));
  CHECK(fs::exists(t.path() / "target/kept.bin"));
}

TEST_CASE(
    "Windows drive review requires verified account identities and a different eligible owner") {
  struct Sid {
    explicit Sid(LPCWSTR text) { REQUIRE(::ConvertStringSidToSidW(text, &value)); }
    ~Sid() { ::LocalFree(value); }
    PSID value = nullptr;
  };
  const Sid account(L"S-1-5-21-123-456-789-1001");
  const Sid admin(L"S-1-5-32-544");
  const Sid domain(L"S-1-5-21-321-654-987-1002");
  const Sid system(L"S-1-5-18");
  constexpr FileIdentity id{321, 99};
  constexpr std::uint64_t ticks = 133'779'841'990'107'401;
  const auto review = win::review_identity(id, ticks, account.value, admin.value, SidTypeAlias);
  REQUIRE(review);
  CHECK(review->identity == id);
  CHECK(review->creation_ticks == ticks);
  CHECK(review->account_sid == "S-1-5-21-123-456-789-1001");
  CHECK(review->owner_sid == "S-1-5-32-544");
  for (const auto kind : {SidTypeUser, SidTypeGroup, SidTypeAlias})
    CHECK(win::review_identity(id, ticks, account.value, domain.value, kind));
  for (const auto kind : {SidTypeComputer, SidTypeUnknown, SidTypeDeletedAccount, SidTypeDomain,
                          SidTypeInvalid, SidTypeWellKnownGroup})
    CHECK_FALSE(win::review_identity(id, ticks, account.value, domain.value, kind));
  CHECK_FALSE(win::review_identity(id, ticks, account.value, account.value, SidTypeUser));
  CHECK_FALSE(win::review_identity(id, ticks, system.value, admin.value, SidTypeAlias));
  CHECK_FALSE(win::review_identity(id, ticks, account.value, nullptr, SidTypeUser));
  CHECK_FALSE(win::review_identity(id, ticks, nullptr, admin.value, SidTypeAlias));
  CHECK_FALSE(win::review_identity({321, 0}, ticks, account.value, admin.value, SidTypeAlias));
  CHECK_FALSE(win::review_identity({0, 99}, ticks, account.value, admin.value, SidTypeAlias));
  CHECK_FALSE(win::review_identity(id, 0, account.value, admin.value, SidTypeAlias));
  for (const auto* forbidden :
       {L"S-1-5-18", L"S-1-5-19", L"S-1-5-20", L"S-1-5-32-545", L"S-1-5-80-101-102-103-104-105",
        L"S-1-5-21-1-2-3", L"S-1-16-12288", L"S-1-1-0"}) {
    const Sid owner(forbidden);
    CHECK_FALSE(win::review_identity(id, ticks, account.value, owner.value, SidTypeUser));
  }
}

TEST_CASE("a manual drive child must be an ordinary user-owned directory") {
  const test::TempDir t;
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  const auto folder = t.path() / "OwnWork";
  fs::create_directory(folder);
  test::write_text(t.path() / "root-file", "keep");
  make_junction(t.path() / "other", folder);
  const auto refused = [&](std::string_view name, DriveRefusal reason) {
    CAPTURE(name);
    const auto checked = dir->owned_folder_at(name);
    REQUIRE_FALSE(checked);
    CHECK(checked.error() == reason);
  };
  for (const std::string name : {"$Recycle.Bin", "Windows", "uSeRs", "Program Files", "EFI",
                                 "Recovery", "ProgramData", "System Volume Information"}) {
    fs::create_directory(t.path() / name);
    refused(name, DriveRefusal::reserved_name);
  }
  refused("absent", DriveRefusal::unverified);
  refused("root-file", DriveRefusal::file);
  refused("other", DriveRefusal::unverified);
  refused("../OwnWork", DriveRefusal::unverified);
  refused("ownwork", DriveRefusal::unverified);
  refused("bad\xff", DriveRefusal::unverified);
  const auto before = dir->stat_at("OwnWork");
  REQUIRE(before);
  const FileIdentity expected{before->dev, before->file_id};
  CHECK(dir->owned_folder_at("OwnWork") == expected);
  const auto drive = t.path().root_path().generic_string();
  for (const auto* name : {"OwnWork", "root-file", "other", "Windows", "ownwork", "../OwnWork"}) {
    CAPTURE(name);
    CHECK_FALSE(ReviewedDriveFolder::open(*dir, drive, name, false));
  }
  CHECK_FALSE(ReviewedDriveFolder::local_drive("//server/share/"));
  CHECK_FALSE(ReviewedDriveFolder::local_drive(t.path().generic_string()));
  CHECK_FALSE(ReviewedDriveFolder::local_drive("/"));
  REQUIRE(::SetFileAttributesW(folder.c_str(), FILE_ATTRIBUTE_HIDDEN));
  refused("OwnWork", DriveRefusal::unverified);
  REQUIRE(::SetFileAttributesW(folder.c_str(), FILE_ATTRIBUTE_SYSTEM));
  refused("OwnWork", DriveRefusal::unverified);
  REQUIRE(::SetFileAttributesW(folder.c_str(), FILE_ATTRIBUTE_NORMAL));
  CHECK(dir->owned_folder_at("OwnWork") == expected);
  fs::rename(folder, t.path() / "Moved");
  fs::create_directory(folder);
  CHECK(dir->owned_folder_at("OwnWork") != expected);
}

TEST_CASE("self usage grows with work") {
  const auto before = self_usage();
  REQUIRE(before);
  // The times of a process grow in steps of 15.6 ms: work until one step has passed.
  volatile std::uint64_t x = 0;
  auto after = self_usage();
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (after && after->user_us == before->user_us && std::chrono::steady_clock::now() < end) {
    for (std::uint64_t i = 0; i < 1'000'000; ++i) x = x * 31 + i;
    after = self_usage();
  }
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
  const auto space = volume_space(t.path().string().c_str());
  REQUIRE(space);
  CHECK(space->total > 0);
  CHECK(space->available <= space->total);
}

TEST_CASE("the home folder is the user profile with forward slashes") {
  const auto home = home_directory();
  REQUIRE(home);
  CHECK(*home == fs::path(std::getenv("USERPROFILE")).generic_string());
  CHECK_FALSE(home->contains('\\'));
}

TEST_CASE("private files: a folder is refused, a file is read, a new file is not replaced") {
  const test::TempDir t;
  CHECK(read_private_file(t.path(), 100).error() == std::errc::invalid_argument);
  test::write_text(t.path() / "token", "secret");
  const auto text = read_private_file(t.path() / "token", 100);
  REQUIRE(text);
  CHECK(*text == "secret");
  CHECK(read_private_file(t.path() / "token", 3).error() == std::errc::file_too_large);
  REQUIRE(replace_file(t.path() / "token", "other", 0600));
  CHECK(test::read_text(t.path() / "token") == "other");
  CHECK(write_new_file(t.path() / "token", "x").error() == std::errc::file_exists);
}

TEST_CASE("a junction is not read as a private file") {
  const test::TempDir t;
  test::write_text(t.path() / "target/file", "x");
  make_junction(t.path() / "jump", t.path() / "target");
  CHECK_FALSE(read_private_file(t.path() / "jump", 100));
}

TEST_CASE("a child runs with its arguments, and its output and exit code come back") {
  const std::vector<std::string> argv{"cmd.exe", "/d", "/c", "echo out& echo err 1>&2& exit /b 3"};
  const auto discard = run_command(argv, Output::discard);
  REQUIRE(discard);
  CHECK(discard->status.code == 3);
  CHECK(discard->text == "out\r\n");
  const auto both = run_command(argv, Output::capture);
  REQUIRE(both);
  CHECK(both->text.contains("out"));
  CHECK(both->text.contains("err"));
}

TEST_CASE("a terminated child has no exit code, and a gone process is not alive") {
  auto child = spawn(std::vector<std::string>{"ping.exe", "-n", "30", "127.0.0.1"}, Output::discard,
                     Output::discard);
  REQUIRE(child);
  CHECK(process_alive(child->pid));
  REQUIRE(terminate(child->pid));
  const auto status = wait_child(child->pid);
  REQUIRE(status);
  CHECK_FALSE(status->code);
  CHECK_FALSE(process_alive(child->pid));
  CHECK_FALSE(process_alive(0));
  CHECK_FALSE(process_alive(-1));
}

TEST_CASE("the wait for a stop ends when a watched cmd.exe ends") {
  auto child = spawn(std::vector<std::string>{"cmd.exe", "/d", "/c", "exit 0"}, Output::discard,
                     Output::discard);
  REQUIRE(child);
  const std::array pids{child->pid};
  const auto event = wait_for_stop(pids);
  REQUIRE(event);
  CHECK(event->exited_pid == child->pid);
  CHECK(event->signal == 0);
  CHECK(wait_child(child->pid)->code == 0);
}

TEST_CASE("a pipe to the child ends its input") {
  auto child =
      spawn(std::vector<std::string>{"sort.exe"}, Output::capture, Output::discard, Input::pipe);
  REQUIRE(child);
  child->input = Fd();
  const auto text = read_all(child->output);
  REQUIRE(text);
  CHECK(text->empty());
  CHECK(wait_child(child->pid)->code == 0);
}

TEST_CASE("a bare program name is looked up in PATH, not in the current folder") {
  const test::TempDir t;
  const fs::path copy = t.path() / "maior-probe.exe";
  fs::copy_file(fs::path(std::getenv("SystemRoot")) / "System32" / "cmd.exe", copy);
  const fs::path before = fs::current_path();
  fs::current_path(t.path());
  const auto bare = spawn(std::vector<std::string>{"maior-probe", "/d", "/c", "exit 7"},
                          Output::discard, Output::discard);
  fs::current_path(before);
  REQUIRE_FALSE(bare);
  CHECK(bare.error() == std::errc::no_such_file_or_directory);
  const auto full =
      run_command(std::vector<std::string>{copy.string(), "/d", "/c", "exit 7"}, Output::discard);
  REQUIRE(full);
  CHECK(full->status.code == 7);
}

TEST_CASE("Windows supports only local confirmation and never shows a stopped alert") {
  CHECK(kFeatures.reveal);
  CHECK(kFeatures.confirm_dialog);
  CHECK_FALSE(kFeatures.confirm_channel);
  CHECK(kFeatures.ssh_sources);
  CHECK(kFeatures.ssh_stream);
  CHECK_FALSE(kFeatures.runner);
  CHECK(system_name() == "Windows");
  std::stop_source stopped;
  stopped.request_stop();
  CHECK(show_alert(Alert{}, stopped.get_token()) == AlertAnswer::cancel);
}

TEST_CASE("the Windows task dialog defaults to cancel and accepts only its explicit button") {
  const Alert alert{.title = "Delete forever?",
                    .message = "D:/test/Папка & stuff\n\n1 file",
                    .cancel_button = "Cancel",
                    .confirm_button = "Delete forever"};
  std::stop_source stop;
  const win::AlertDialog dialog(alert, stop.get_token());
  const auto config = dialog.config();
  CHECK(config.hwndParent == nullptr);
  CHECK((config.dwFlags & TDF_POSITION_RELATIVE_TO_WINDOW) == 0);
  REQUIRE(config.cButtons == 2);
  CHECK(config.nDefaultButton == IDCANCEL);
  CHECK(config.pButtons[0].nButtonID == IDCANCEL);
  CHECK(std::wstring_view(config.pButtons[0].pszButtonText) == L"Cancel");
  CHECK(std::wstring_view(config.pButtons[1].pszButtonText) == L"Delete forever");
  CHECK(std::wstring_view(config.pszContent) == L"D:/test/Папка & stuff\n\n1 file");
  CHECK((config.dwFlags & TDF_CALLBACK_TIMER) != 0);
  CHECK((config.dwFlags & TDF_ALLOW_DIALOG_CANCELLATION) != 0);
  CHECK((config.dwFlags & TDF_ENABLE_HYPERLINKS) == 0);
  CHECK(config.pfCallback != nullptr);
  const int remove = config.pButtons[1].nButtonID;
  CHECK(dialog.answer(S_OK, IDCANCEL) == AlertAnswer::cancel);
  CHECK(dialog.answer(S_OK, IDOK) == AlertAnswer::cancel);
  CHECK(dialog.answer(E_FAIL, remove) == AlertAnswer::cancel);
  CHECK(dialog.answer(S_FALSE, remove) == AlertAnswer::cancel);
  CHECK(dialog.answer(S_OK, remove) == AlertAnswer::confirm);
  stop.request_stop();
  CHECK(dialog.answer(S_OK, remove) == AlertAnswer::cancel);
  CHECK(show_alert(alert, stop.get_token()) == AlertAnswer::cancel);
  Alert expired = alert;
  expired.timeout = std::chrono::milliseconds(0);
  CHECK(win::AlertDialog(expired, {}).answer(S_OK, remove) == AlertAnswer::cancel);
  CHECK(show_alert(expired, {}) == AlertAnswer::cancel);
}

TEST_CASE("desktop alert rejects malformed window handles and unrelated windows") {
  for (const std::string text : {"", "0", "1x", "-1", " 12", "0x12", "18446744073709551616"}) {
    CAPTURE(text);
    CHECK(win::AlertDialog::owner(text) == nullptr);
  }
  const auto desktop = reinterpret_cast<std::uintptr_t>(::GetDesktopWindow());
  CHECK(win::AlertDialog::owner(std::to_string(desktop)) == nullptr);
}

TEST_CASE("a Windows handle takes a single child name, never a path or a stream") {
  const test::TempDir t;
  test::write_text(t.path() / "kept" / "data.txt", "keep");
  const auto dir = Dir::open(t.path());
  REQUIRE(dir);
  for (const std::string part : {"", ".", "..", "kept/data.txt", "kept\\data.txt", "kept:stream"}) {
    CAPTURE(part);
    CHECK_FALSE(dir->stat_at(part));
    CHECK_FALSE(dir->open_at(part.c_str()));
    CHECK_FALSE(dir->remove_at(part, false));
  }
  CHECK(test::read_text(t.path() / "kept" / "data.txt") == "keep");
}

}  // namespace
}  // namespace maior::os
