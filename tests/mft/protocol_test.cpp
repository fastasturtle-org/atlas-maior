#include "mft/protocol.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <format>

#include "mft/catalog.h"
#include "mft/records.h"
#include "scan/windows_mft.h"
#include "scan/windows_mft_scope.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::mft {
namespace {

constexpr Request request{.root_id = 17, .volume = 42, .path_size = 7};
constexpr os::DirInfo root{.dev = 42, .file_id = 17, .allocated = 4096};
constexpr auto path = "C:/tree";

struct Reply {
  std::string bytes;

  void put(const Frame& frame, std::string_view name = {}) {
    bytes.append(reinterpret_cast<const char*>(&frame), sizeof(frame));
    bytes.append(name);
  }
  void finish(std::size_t count) {
    put({.id = 17, .allocated = kProtocol, .logical = count, .type = Type::complete});
  }
  std::optional<ScanResult> parse(std::stop_token stop = {}, bool files = true) const {
    std::string_view input(bytes);
    return receive(request, path, root, {.file_mode = files, .stop = stop},
                   [&](void* target, std::size_t length) {
                     if (length > input.size()) return false;
                     std::memcpy(target, input.data(), length);
                     input.remove_prefix(length);
                     return true;
                   });
  }
};

TEST_CASE("reader failures use a fixed code even for a missing final frame or an unknown exit") {
  CHECK(failure_code(0) == "incomplete_metadata");
  CHECK(failure_code(static_cast<std::uint32_t>(ReaderExit::index)) == "index_unavailable");
  CHECK(failure_code(static_cast<std::uint32_t>(ReaderExit::memory)) == "memory_limit");
  CHECK(failure_code(static_cast<std::uint32_t>(ReaderExit::scope)) == "scope_changed");
  CHECK(failure_code(static_cast<std::uint32_t>(ReaderExit::timeout)) == "reader_timeout");
  CHECK(failure_code(0xdeadbeef) == "reader_failed");
}

TEST_CASE("a diagnostic request cannot disable validation or cancellation") {
  for (const auto mode : {Measurement::none, Measurement::timed, Measurement::unbounded}) {
    auto other = request;
    other.measurement = mode;
    CHECK(valid_request(other, path));
    other.reserved = 1;
    CHECK_FALSE(valid_request(other, path));
    std::stop_source stop;
    os::win::NtfsChannel channel(nullptr, stop.get_token());
    channel.begin_scan(mode);
    CHECK_FALSE(channel.stopped());
    stop.request_stop();
    CHECK(channel.stopped());
  }
  auto other = request;
  other.measurement = static_cast<Measurement>(3);
  CHECK_FALSE(valid_request(other, path));
}

TEST_CASE("the reader reports stage timings separately from directory counts") {
  ScanDiagnostics result{.approval_ms = 2700.0};
  ReaderReport input{.table_us = 101250,
                     .index_us = 180000,
                     .scope_us = 250500,
                     .indexed_dirs = 4,
                     .listed_dirs = 2,
                     .denied_dirs = 1};
  input.listings.record(listing_bit(ListingReason::dos_alias), 7, 8100);
  input.listings.record(
      listing_bit(ListingReason::child_reparse) | listing_bit(ListingReason::dos_alias), 13, 4200);
  REQUIRE(accept_report(input, result));
  CHECK(result.stage == "complete");
  CHECK(result.approval_ms == 2700.0);
  CHECK(result.table_ms == 101.25);
  CHECK(result.index_ms == 180.0);
  CHECK(result.scope_ms == 250.5);
  CHECK(result.indexed_dirs == 4);
  CHECK(result.listed_dirs == 2);
  CHECK(result.denied_dirs == 1);
  const auto& alias = result.listings[ListingReason::dos_alias];
  CHECK(alias.primary == 1);
  CHECK(alias.any == 2);
  CHECK(alias.only == 1);
  CHECK(alias.entries == 7);
  CHECK(alias.elapsed_ns == 8100);
  const auto& reparse = result.listings[ListingReason::child_reparse];
  CHECK(reparse.primary == 1);
  CHECK(reparse.any == 1);
  CHECK(reparse.only == 0);
  CHECK(reparse.entries == 13);
  CHECK(reparse.elapsed_ns == 4200);
  input.outcome = ReaderExit::scope;
  REQUIRE(accept_report(input, result));
  CHECK(result.stage == "scope");
  input.outcome = ReaderExit::index;
  CHECK_FALSE(accept_report(input, result));
  CHECK_FALSE(accept_report({.indexed_dirs = kMaxDirectories, .listed_dirs = 1}, result));
  CHECK_FALSE(accept_report({.outcome = ReaderExit::channel}, result));
  CHECK_FALSE(accept_report({}, result));
  CHECK(result.stage == "scope");
  REQUIRE(accept_report({.table_us = 8200, .outcome = ReaderExit::table}, result));
  CHECK(result.stage == "table");
  CHECK(result.indexed_dirs == 0);
  CHECK(result.listings[ListingReason::dos_alias].any == 0);
  CHECK_FALSE(accept_report(
      {.outcome = ReaderExit::table_layout, .layout = static_cast<Layout>(999)}, result));
  CHECK_FALSE(accept_report({.outcome = ReaderExit::table_layout, .reserved = 1}, result));
  CHECK_FALSE(accept_report({.indexed_dirs = 1, .layout = Layout::extent_fixup}, result));
  REQUIRE(
      accept_report({.outcome = ReaderExit::table_layout, .layout = Layout::list_read}, result));
  CHECK(result.stage == "table_layout");
  CHECK(result.layout == "list_read");
  REQUIRE(accept_report({.indexed_dirs = 2, .layout = Layout::external}, result));
  CHECK(result.layout == "external");
  CHECK(result.listed_dirs == 0);
  CHECK(std::ranges::all_of(result.listings.counts, [](const auto& count) {
    return !count.primary && !count.any && !count.only && !count.entries && !count.elapsed_ns;
  }));
}

TEST_CASE("a diagnostic trailer cannot attribute more listings than the reader visited") {
  ReaderReport input{.scope_us = 50, .indexed_dirs = 1, .listed_dirs = 1};
  input.listings.record(
      listing_bit(ListingReason::child_reparse) | listing_bit(ListingReason::dos_alias), 4, 1700);
  ScanDiagnostics result;
  REQUIRE(accept_report(input, result));
  auto& primary = input.listings[ListingReason::child_reparse];
  auto& secondary = input.listings[ListingReason::dos_alias];
  SECTION("no listing reported") { input.listed_dirs = 0; }
  SECTION("unaccounted listing") { ++input.listed_dirs; }
  SECTION("primary not observed") { primary.any = 0; }
  SECTION("same cause counted twice") { secondary.any = 2; }
  SECTION("exclusive count exceeds primary count") { secondary.only = 1; }
  SECTION("overlap lacks a second cause") { secondary.any = 0; }
  SECTION("exclusive cause also has a secondary reason") { primary.only = 1; }
  SECTION("secondary reason owns entries") { secondary.entries = 1; }
  SECTION("secondary reason owns time") { secondary.elapsed_ns = 1; }
  SECTION("live listings outlast the entire scope") { primary.elapsed_ns = 51000; }
  SECTION("too many listed entries") { primary.entries = kMaxEntries + 1; }
  SECTION("a secondary reason precedes its primary") {
    secondary.any = 0;
    input.listings[ListingReason::child_extension].any = 1;
  }
  CHECK_FALSE(accept_report(input, result));
  CHECK(result.listed_dirs == 1);
  CHECK(result.listings[ListingReason::dos_alias].any == 1);
}

TEST_CASE("the metadata request binds one local path and version") {
  CHECK(valid_request(request, path));
  for (const auto& value :
       {"C:", "C:/./work", "C:/a/../b", "C://", "C:/a:b", "C:/a\\b", "//remote/a", "C:/x/"}) {
    auto other = request;
    other.path_size = static_cast<std::uint32_t>(std::strlen(value));
    CHECK_FALSE(valid_request(other, value));
  }
  auto other = request;
  other.protocol++;
  CHECK_FALSE(valid_request(other, path));
  other = request;
  other.root_id = 0;
  CHECK_FALSE(valid_request(other, path));
  CHECK_FALSE(component(std::string_view("a\0b", 3)));
  CHECK_FALSE(component("\xff"));
}

TEST_CASE("a complete reply counts each visible name, denial, size and folder identity") {
  Reply stream;
  stream.put({.id = 38, .size = 4, .type = Type::folder}, "data");
  stream.put({.id = 39, .size = 4, .type = Type::folder}, "deny");
  stream.put({.id = 17, .type = Type::listed});
  stream.put({.id = 39, .parent = 2, .type = Type::denied});
  for (auto name : {"a", "b"})
    stream.put({.id = 40, .allocated = 40, .logical = 37, .parent = 1, .size = 1}, name);
  stream.put({.id = 38, .parent = 1, .type = Type::listed});
  stream.finish(4);
  const auto result = stream.parse();
  REQUIRE(result);
  CHECK(result->reader == ScanReader::mft);
  CHECK(result->root().total == Totals{4136, 37, 2, 2});
  REQUIRE(result->dirs.size() == 3);
  CHECK(result->dirs[1].identity == os::FileIdentity{42, 38});
  REQUIRE(result->files);
  CHECK(result->file_count() == 2);
  const auto& files = result->files->front();
  REQUIRE(files.records.size() == 2);
  CHECK(files.records[0].allocated == 40);
  CHECK(files.records[1].logical == 0);
  REQUIRE(files.hard_links.size() == 2);
  CHECK(files.hard_links[1].file_id == 40);
  CHECK(files.hard_links[1].logical == 37);
  REQUIRE(result->errors.size() == 1);
  CHECK(result->errors.front().path.generic_string() == "C:/tree/deny");
  std::stop_source stop;
  stop.request_stop();
  CHECK_FALSE(stream.parse(stop.get_token()));
  stream.bytes.pop_back();
  CHECK_FALSE(stream.parse());
}

TEST_CASE("the decoder keeps full IDs and sizes and saturates after removing duplicate charges") {
  Reply stream;
  const auto huge = UINT64_MAX / 2 + 1;
  for (const auto name : {"a", "b", "c"})
    stream.put({.id = 47, .allocated = huge, .logical = UINT32_MAX, .size = 1}, name);
  // Same low record number with a different sequence. Also forces the wide size path.
  stream.put({.id = 47 + (1ULL << 48), .allocated = 17, .logical = UINT32_MAX + 20ULL, .size = 1},
             "d");
  stream.put({.id = 48, .allocated = 4, .logical = UINT64_MAX, .size = 1}, "e");
  stream.put({.id = 17, .type = Type::listed});
  stream.finish(5);
  for (bool files : {false, true}) {
    const auto result = stream.parse({}, files);
    REQUIRE(result);
    CHECK(result->root().total == Totals{4096 + huge + 21, UINT64_MAX, 5, 0});
    CHECK(result->files.has_value() == files);
    if (files) CHECK(result->files->front().hard_links.size() == 3);
  }
}

TEST_CASE("the decoder handles aliases across file chunks and a folder prefix") {
  Reply stream;
  constexpr std::uint32_t count = 32770;
  stream.put({.id = 23, .size = 1, .type = Type::folder}, "a");
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto name = std::format("a.{:05}", i);
    stream.put({.id = i == count - 1 ? 50u : 50u + i,
                .allocated = 4096,
                .logical = 17,
                .size = static_cast<std::uint16_t>(name.size())},
               name);
  }
  stream.put({.id = 17, .type = Type::listed});
  stream.put({.id = 50, .allocated = 4096, .logical = 17, .parent = 1, .size = 1}, "z");
  stream.put({.id = 23, .parent = 1, .type = Type::listed});
  stream.finish(count + 2);
  for (bool files : {false, true}) {
    const auto result = stream.parse({}, files);
    REQUIRE(result);
    CHECK(result->root().total == Totals{4096ULL * count, 17ULL * (count - 1), count + 1, 1});
    CHECK(result->dirs[1].own == Totals{4096, 17, 1, 0});
    if (files) {
      REQUIRE(result->files->size() == 2);
      CHECK(result->files->front().records.front().allocated == 0);
      CHECK(result->files->back().records.back().allocated == 4096);
      CHECK(result->files->back().hard_links.size() == 2);
    }
  }
}

TEST_CASE("an incomplete or inconsistent NTFS listing cannot become a map") {
  Reply stream;
  SECTION("no root listing") { stream.finish(0); }
  SECTION("wrong parent") { stream.put({.id = 4, .parent = 1, .size = 1}, "a"); }
  SECTION("traversal") { stream.put({.id = 4, .size = 2}, ".."); }
  SECTION("alias to the root") { stream.put({.id = 17, .size = 1, .type = Type::folder}, "a"); }
  SECTION("duplicate names") {
    for (int i = 0; i < 2; ++i) stream.put({.id = 4, .size = 1}, "a");
  }
  SECTION("a denied folder has children") {
    stream.put({.id = 38, .size = 1, .type = Type::folder}, "d");
    stream.put({.id = 17, .type = Type::listed});
    stream.put({.id = 40, .parent = 1, .size = 1}, "x");
    stream.put({.id = 38, .parent = 1, .type = Type::denied});
    stream.finish(2);
  }
  SECTION("wrong identity") { stream.put({.id = 18, .type = Type::listed}); }
  SECTION("incorrect count") {
    stream.put({.id = 17, .type = Type::listed});
    stream.finish(1);
  }
  stream.put({.id = 17, .type = Type::listed});
  stream.finish(1);
  CHECK_FALSE(stream.parse());
}

struct MemoryVolume {
  static constexpr std::int64_t when = 116444736000000000 + 1230000000;
  Geometry geometry{.valid_length = 32768, .total_clusters = 9, .mft_start_lcn = 1};
  std::vector<std::byte> bytes = std::vector<std::byte>(9 * 4096);
  int reads = 0;
  void write(std::size_t n, const test::RecordBuilder& builder) {
    auto raw = builder.build();
    std::memcpy(bytes.data() + 4096 + n * 1024, raw.data(), raw.size());
  }
  MemoryVolume() {
    write(0, test::RecordBuilder().non_resident(
                 AttributeType::data, u"",
                 {.last_vcn = 7,
                  .allocated = 32768,
                  .size = 32768,
                  .runs = {std::byte{0x11}, std::byte{8}, std::byte{1}, std::byte{0}}}));
    write(5, test::RecordBuilder().header(5, 1, true, true).standard_information(when, when));
    write(24, test::RecordBuilder()
                  .header(8, 1, true, true)
                  .standard_information(when, when)
                  .file_name(test::reference(5, 5), u"root", NameSpace::win32));
    write(25, test::RecordBuilder()
                  .standard_information(when, when)
                  .file_name(test::reference(24, 8), u"данные", NameSpace::win32)
                  .resident_data(37));
    write(26, test::RecordBuilder()
                  .standard_information(when, when)
                  .file_name(test::reference(5, 5), u"sibling", NameSpace::win32)
                  .resident_data(11));
  }
  ReadVolume source() {
    return [this](std::uint64_t at, std::span<std::byte> out) -> std::expected<void, std::string> {
      ++reads;
      if (reinterpret_cast<std::uintptr_t>(out.data()) % 4096)
        return std::unexpected("unaligned read");
      if (at > bytes.size() || out.size() > bytes.size() - at) return std::unexpected("bounds");
      std::memcpy(out.data(), bytes.data() + at, out.size());
      return {};
    };
  }
};

TEST_CASE("volume reads remain aligned across fragmented runs") {
  Geometry geometry{.cluster_size = 512};
  int calls = 0;
  auto fill = volume_chunks(
      geometry, {{0, 3, 1}, {1, 24, 7}},
      [&](std::uint64_t at, std::span<std::byte> data) -> std::expected<void, std::string> {
        ++calls;
        CHECK(reinterpret_cast<std::uintptr_t>(data.data()) % 4096 == 0);
        CHECK(at == (calls == 1 ? 3u : 24u) * 512u);
        std::ranges::fill(data, calls == 1 ? std::byte{1} : std::byte{2});
        return {};
      });
  std::vector<std::byte> bytes(4097);
  REQUIRE(fill(0, std::span(bytes).subspan(1)).value() == 4096);
  CHECK(calls == 2);
  CHECK(bytes[512] == std::byte{1});
  CHECK(bytes[513] == std::byte{2});
}

ListingMask reasons_for(const Catalog& catalog, const os::DirInfo& parent) {
  std::vector<Child> children;
  ListingMask reasons = 0;
  REQUIRE_FALSE(catalog.children(parent, children, &reasons));
  return reasons;
}

TEST_CASE("a counted DOS alias needs exactly one Win32 name in the same folder generation") {
  MemoryVolume disk;
  const os::DirInfo parent{.file_id = test::reference(24, 8), .modified = 123};
  auto short_parent = parent.file_id;
  auto name_space = NameSpace::win32;
  std::uint16_t links = 2;
  auto expected = ListingReason::other_link_count;
  SECTION("the two names share a parent") { expected = ListingReason::dos_alias; }
  SECTION("the short name belongs to a different folder") { short_parent = test::reference(5, 5); }
  SECTION("the short name belongs to a different generation") {
    short_parent = test::reference(24, 7);
  }
  SECTION("a POSIX name and a DOS name") { name_space = NameSpace::posix; }
  SECTION("a higher link count") { links = 3; }
  disk.write(25, test::RecordBuilder()
                     .header(1, links, true, false)
                     .standard_information(disk.when, disk.when)
                     .file_name(short_parent, u"LONGNA~1.TXT", NameSpace::dos)
                     .file_name(parent.file_id, u"Long name.txt", name_space)
                     .resident_data(37));
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  CHECK(reasons_for(catalog, parent) == listing_bit(expected));
  // The USN pass sees the omitted record. It is not a second, missing row.
  catalog.observe(test::reference(25, 1), parent.file_id, 1024, u"Long name.txt", false, false);
  CHECK(reasons_for(catalog, parent) == listing_bit(expected));
  CHECK(reasons_for(catalog, {.file_id = test::reference(24, 9), .modified = 124}) ==
        listing_bit(ListingReason::folder_identity));
}

TEST_CASE("two names on a child directory distinguish a counted alias from two Win32 names") {
  MemoryVolume disk;
  const os::DirInfo parent{.file_id = test::reference(24, 8), .modified = 123};
  for (const auto space : {NameSpace::dos, NameSpace::win32}) {
    disk.write(25, test::RecordBuilder()
                       .header(1, 2, true, true)
                       .standard_information(disk.when, disk.when)
                       .file_name(parent.file_id, u"Long name", NameSpace::win32)
                       .file_name(parent.file_id, u"LONGNA~1", space));
    Catalog catalog;
    REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
    catalog.observe(test::reference(25, 1), parent.file_id, 1024, u"Long name", true, false);
    const auto expected =
        space == NameSpace::dos ? ListingReason::dos_alias : ListingReason::multiple_names;
    CHECK(reasons_for(catalog, parent) == listing_bit(expected));
  }
}

TEST_CASE("an omitted record still requires a listing if USN moves it to another folder") {
  MemoryVolume disk;
  const os::DirInfo original{.file_id = test::reference(24, 8), .modified = 123};
  const os::DirInfo destination{.file_id = test::reference(5, 5), .modified = 123};
  disk.write(25, test::RecordBuilder()
                     .standard_information(disk.when, disk.when)
                     .file_name(original.file_id, u"incomplete", NameSpace::win32));
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  catalog.observe(test::reference(25, 1), original.file_id, 1024, u"incomplete", false, false);
  CHECK(reasons_for(catalog, original) == listing_bit(ListingReason::incomplete_child));
  SECTION("the same record moved") {
    catalog.observe(test::reference(25, 1), destination.file_id, 1024, u"incomplete", false, false);
    CHECK(reasons_for(catalog, destination) == listing_bit(ListingReason::incomplete_child));
  }
  SECTION("another generation reused the slot in a parent already requesting a listing") {
    catalog.observe(test::reference(26, 1), destination.file_id, 1024, u"sibling", false, true);
    catalog.observe(test::reference(25, 2), destination.file_id, 1024, u"new", false, false);
    CHECK(reasons_for(catalog, destination) ==
          (listing_bit(ListingReason::child_reparse) | listing_bit(ListingReason::missing_row)));
  }
}

TEST_CASE("hard links request a live listing for every parent") {
  MemoryVolume disk;
  disk.write(25, test::RecordBuilder()
                     .header(7, 2, true, false)
                     .standard_information(disk.when, disk.when)
                     .file_name(test::reference(24, 8), u"link A", NameSpace::win32)
                     .file_name(test::reference(5, 5), u"link B", NameSpace::win32)
                     .resident_data(37));
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  for (auto id : {test::reference(24, 8), test::reference(5, 5)}) {
    const os::DirInfo parent{.file_id = id, .modified = 123};
    catalog.observe(test::reference(25, 7), id, 1024, u"link A", false, false);
    CHECK(reasons_for(catalog, parent) == listing_bit(ListingReason::multiple_names));
  }
}

TEST_CASE("the MFT catalog exposes only immediate children of the current file reference") {
  MemoryVolume disk;
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  std::vector<Child> children;
  const os::DirInfo parent{.file_id = test::reference(24, 8), .modified = 123};
  ListingMask reasons = 0;
  CHECK_FALSE(catalog.children(parent, children, &reasons));
  CHECK(reasons == listing_bit(ListingReason::unconfirmed_row));
  catalog.observe(test::reference(25, 1), parent.file_id, 1024, u"данные", false, false);
  REQUIRE(catalog.children(parent, children, &reasons));
  CHECK(reasons == 0);
  REQUIRE(children.size() == 1);
  CHECK(children[0].name == "данные");
  CHECK(children[0].frame.id == test::reference(25, 1));
  CHECK(children[0].frame.allocated == 40);
  CHECK(children[0].frame.logical == 37);
  CHECK(reasons_for(catalog, {.file_id = test::reference(24, 9), .modified = 123}) ==
        listing_bit(ListingReason::folder_identity));
  CHECK(reasons_for(catalog, {.file_id = parent.file_id, .modified = 124}) ==
        listing_bit(ListingReason::folder_modified));
  CHECK(reasons_for(catalog, {.file_id = test::reference(200, 2), .modified = 123}) ==
        listing_bit(ListingReason::folder_identity));
}

TEST_CASE("the NTFS reader rejects broken geometry, extents, cancellation and torn writes") {
  Catalog catalog;
  MemoryVolume disk;
  SECTION("cancel") {
    CHECK_FALSE(catalog.load(disk.geometry, disk.source(), [] { return true; }));
    CHECK(disk.reads == 0);
    return;
  }
  SECTION("nonsensical record size") { disk.geometry.record_size = 0; }
  SECTION("an extent beyond the device") { disk.geometry.total_clusters = 8; }
  SECTION("too many records") { disk.geometry.valid_length = (kMaxRecords + 1) * 1024ULL; }
  SECTION("a short device") { disk.bytes.resize(disk.bytes.size() - 512); }
  SECTION("a torn file") { disk.bytes[4096 + 25 * 1024 + 510] ^= std::byte{1}; }
  CHECK_FALSE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
}

TEST_CASE("a failed MFT read reports the exact stage without returning record contents") {
  MemoryVolume disk;
  std::string_view expected;
  SECTION("layout") {
    disk.geometry.record_size = 0;
    expected = "table_layout";
  }
  SECTION("read") {
    disk.bytes.resize(disk.bytes.size() - 512);
    expected = "table_read";
  }
  SECTION("record") {
    disk.bytes[4096 + 25 * 1024] = std::byte{1};
    expected = "table_header";
  }
  SECTION("fixup") {
    disk.bytes[4096 + 25 * 1024 + 510] ^= std::byte{1};
    expected = "table_torn";
  }
  SECTION("parent") {
    disk.write(
        25, test::RecordBuilder().file_name(test::reference(500, 7), u"sample", NameSpace::win32));
    expected = "table_parent";
  }
  Catalog catalog;
  REQUIRE_FALSE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  CHECK(failure_code(static_cast<std::uint32_t>(catalog.failure())) == "table_unavailable");
  ScanDiagnostics result;
  REQUIRE(accept_report(
      {.table_us = 7530, .outcome = catalog.failure(), .layout = catalog.layout()}, result));
  CHECK(result.stage == expected);
  CHECK(result.layout == (expected == "table_layout" ? "geometry" : "simple"));
}

TEST_CASE("a DOS alias without a high link count leaves a confirmed child in the index") {
  MemoryVolume disk;
  const os::DirInfo parent{.file_id = test::reference(24, 8), .modified = 123};
  disk.write(25, test::RecordBuilder()
                     .header(1, 1, true, false)
                     .standard_information(disk.when, disk.when)
                     .file_name(parent.file_id, u"Long name.txt", NameSpace::win32)
                     .file_name(parent.file_id, u"LONGNA~1.TXT", NameSpace::dos)
                     .resident_data(37));
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  catalog.observe(test::reference(25, 1), parent.file_id, 1024, u"Long name.txt", false, false);
  ListingMask reasons = listing_bit(ListingReason::dos_alias);
  std::vector<Child> children;
  REQUIRE(catalog.children(parent, children, &reasons));
  CHECK(reasons == 0);
  REQUIRE(children.size() == 1);
  CHECK(children[0].name == "Long name.txt");
}

TEST_CASE("the directory and its parent receive distinct reasons for the same record") {
  MemoryVolume disk;
  const os::DirInfo parent{.file_id = test::reference(5, 5), .modified = 123};
  const os::DirInfo child{.file_id = test::reference(24, 8), .modified = 123};
  test::RecordBuilder entry;
  entry.header(8, 1, true, true)
      .standard_information(disk.when, disk.when)
      .file_name(parent.file_id, u"root", NameSpace::win32);
  auto self = ListingReason::dir_attribute_list;
  auto owner = ListingReason::child_attribute_list;
  SECTION("attribute list") {
    const test::ListItem items[]{{.record = child.file_id}};
    entry.attribute_list(items);
  }
  SECTION("junction") {
    entry.reparse(0xa0000003);
    self = ListingReason::dir_reparse;
    owner = ListingReason::child_reparse;
  }
  disk.write(24, entry);
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  catalog.observe(child.file_id, parent.file_id, 1024, u"root", true,
                  self == ListingReason::dir_reparse);
  CHECK(reasons_for(catalog, child) == listing_bit(self));
  CHECK(reasons_for(catalog, parent) == listing_bit(owner));
}

TEST_CASE("a child reparse point can also lack its data stream") {
  MemoryVolume disk;
  disk.write(25, test::RecordBuilder()
                     .standard_information(disk.when, disk.when)
                     .file_name(test::reference(24, 8), u"junction", NameSpace::win32)
                     .reparse(0xa0000003));
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  CHECK(reasons_for(catalog, {.file_id = test::reference(24, 8), .modified = 123}) ==
        (listing_bit(ListingReason::child_reparse) | listing_bit(ListingReason::incomplete_child)));
}

TEST_CASE("the scoped reader cannot emit a sibling or read from a different root identity") {
  const test::TempDir temp;
  const auto base = std::filesystem::canonical(temp.path());
  const auto selected = base / "selected";
  test::write_file(selected / "nested/item", 30);
  test::write_file(base / "other/private", 40);
  const auto name = selected.generic_string();
  const auto identity = os::identity_of(name);
  REQUIRE(identity);
  Request current{.root_id = identity->file_id,
                  .volume = identity->dev,
                  .path_size = static_cast<std::uint32_t>(name.size())};
  std::vector<std::string> seen;
  const auto send = [&](const Frame&, std::string_view child) {
    if (!child.empty()) seen.emplace_back(child);
    return true;
  };
  // An empty catalog forces the listing fallback and cannot finalize a fast scan.
  Catalog empty;
  ReaderReport report;
  CHECK_FALSE(os::win::send_scope(current, name, empty, send, [] { return false; }, &report));
  CHECK(report.listed_dirs == 2);
  CHECK(report.indexed_dirs == 0);
  CHECK(report.denied_dirs == 0);
  const auto& listed = report.listings[ListingReason::folder_identity];
  CHECK(listed.primary == 2);
  CHECK(listed.any == 2);
  CHECK(listed.only == 2);
  CHECK(listed.entries == 2);
  CHECK(seen == std::vector<std::string>{"nested", "item"});
  seen.clear();
  CHECK_FALSE(os::win::send_scope(current, name, empty, send, [] { return true; }));
  CHECK(seen.empty());
  current.root_id++;
  ReaderReport rejected;
  CHECK_FALSE(os::win::send_scope(current, name, empty, send, [] { return false; }, &rejected));
  CHECK(rejected.listed_dirs == 0);
  CHECK(rejected.listings[ListingReason::folder_identity].any == 0);
  CHECK(seen.empty());
}

TEST_CASE("missing, renamed or changed entries require a current listing even within a second") {
  MemoryVolume disk;
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  const os::DirInfo parent{.file_id = test::reference(24, 8), .modified = 123};
  const auto ref = test::reference(25, 1);
  auto expected = ListingReason::unconfirmed_row;
  SECTION("removed") {}
  SECTION("renamed") {
    catalog.observe(ref, parent.file_id, 1024, u"new", false, false);
    expected = ListingReason::name_changed;
  }
  SECTION("rewritten") {
    catalog.observe(ref, parent.file_id, 1030, u"данные", false, false);
    expected = ListingReason::usn_changed;
  }
  SECTION("missing USN") {
    catalog.observe(ref, parent.file_id, 0, u"данные", false, false);
    expected = ListingReason::usn_missing;
  }
  SECTION("reused record number") {
    catalog.observe(test::reference(25, 2), parent.file_id, 1024, u"данные", false, false);
    expected = ListingReason::id_changed;
  }
  SECTION("sibling moved inside") {
    catalog.observe(test::reference(26, 1), parent.file_id, 1024, u"sibling", false, false);
    expected = ListingReason::parent_changed;
  }
  SECTION("file became a directory") {
    catalog.observe(ref, parent.file_id, 1024, u"данные", true, false);
    expected = ListingReason::type_changed;
  }
  SECTION("a new file") {
    catalog.observe(ref, parent.file_id, 1024, u"данные", false, false);
    catalog.observe(test::reference(27, 1), parent.file_id, 1250, u"extra", false, false);
    expected = ListingReason::missing_row;
  }
  SECTION("now a reparse point") {
    catalog.observe(ref, parent.file_id, 1024, u"данные", false, true);
    expected = ListingReason::child_reparse;
  }
  CHECK(reasons_for(catalog, parent) == listing_bit(expected));
}

TEST_CASE("repeated observations contribute each reason once to one live directory") {
  MemoryVolume disk;
  Catalog catalog;
  REQUIRE(catalog.load(disk.geometry, disk.source(), [] { return false; }));
  const os::DirInfo parent{.file_id = test::reference(24, 8), .modified = 123};
  for (int i = 0; i < 2; ++i) {
    catalog.observe(test::reference(25, 1), parent.file_id, 1030, u"renamed", false, false);
    catalog.observe(test::reference(27, 1), parent.file_id, 1250, u"extra", false, false);
  }
  const auto reasons = reasons_for(catalog, parent);
  CHECK(reasons ==
        (listing_bit(ListingReason::missing_row) | listing_bit(ListingReason::usn_changed) |
         listing_bit(ListingReason::name_changed)));
  ListingBreakdown counts;
  counts.record(reasons, 8, 1660);
  for (const auto reason :
       {ListingReason::missing_row, ListingReason::usn_changed, ListingReason::name_changed}) {
    const auto& count = counts[reason];
    const bool first = reason == ListingReason::missing_row;
    CHECK(count.primary == (first ? 1u : 0u));
    CHECK(count.any == 1);
    CHECK(count.only == 0);
    CHECK(count.entries == (first ? 8u : 0u));
    CHECK(count.elapsed_ns == (first ? 1660u : 0u));
  }
}

TEST_CASE("a cancelled MFT scan never asks Windows to run a helper") {
  test::TempDir temp;
  std::stop_source stop;
  stop.request_stop();
  const auto result = scan(temp.path(), {.stop = stop.get_token(), .reader = ScanReader::mft});
  REQUIRE_FALSE(result);
  CHECK(result.error() == std::errc::operation_canceled);
}

}  // namespace
}  // namespace maior::mft
