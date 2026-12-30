#include "mft/ntfs.h"

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <vector>

#include "mft/reader.h"
#include "mft/records.h"

namespace maior::mft {
namespace {

using test::RecordBuilder;
using test::reference;

std::vector<std::byte> bytes_of(std::initializer_list<int> values) {
  std::vector<std::byte> bytes;
  for (const int value : values) bytes.push_back(static_cast<std::byte>(value));
  return bytes;
}

std::u16string name_of(const ParseOutput& out, const NameRef& name) {
  return out.pool.substr(name.offset, name.length);
}

TEST_CASE("file references keep the record number in 48 bits") {
  const std::uint64_t value = reference(0x1'2345'6789, 7);
  CHECK(record_of(value) == 0x1'2345'6789);
  CHECK(sequence_of(value) == 7);
}

TEST_CASE("the fixup puts back the last bytes of each block") {
  // A name long enough to cross the end of the first 512-byte block.
  const std::u16string name(200, u'x');
  std::vector<std::byte> record =
      RecordBuilder().file_name(reference(5, 5), name, NameSpace::win32).build(0x0BAD);
  std::uint16_t end_of_block = 0;
  std::memcpy(&end_of_block, record.data() + 510, 2);
  REQUIRE(end_of_block == 0x0BAD);

  REQUIRE(apply_fixup(record) == FixupResult::ok);
  RecordFacts facts;
  ParseOutput out;
  REQUIRE(parse_record(record, 40, facts, out) == RecordStatus::ok);
  REQUIRE(out.names.size() == 1);
  CHECK(name_of(out, out.names[0]) == name);
}

TEST_CASE("the fixup finds torn records and records without a signature") {
  std::vector<std::byte> torn = RecordBuilder().build(0x1111);
  torn[1022] = std::byte{0x22};
  CHECK(apply_fixup(torn) == FixupResult::torn);

  std::vector<std::byte> empty = test::empty_record();
  CHECK(apply_fixup(empty) == FixupResult::not_a_record);

  std::vector<std::byte> record = RecordBuilder().build();
  std::vector<std::byte> facts_record = record;
  RecordFacts facts;
  ParseOutput out;
  facts_record[1022] = std::byte{0x33};
  CHECK(read_record(facts_record, 3, facts, out) == RecordStatus::torn);
  CHECK(read_record(record, 3, facts, out) == RecordStatus::ok);
}

TEST_CASE("run lists decode lengths, signed offsets and holes") {
  // 0x18 clusters at 0x5634, then 0x10 clusters 16 clusters back, a hole of 5, then 0x100 at +1.
  const std::vector<std::byte> list = bytes_of(
      {0x21, 0x18, 0x34, 0x56, 0x11, 0x10, 0xF0, 0x01, 0x05, 0x12, 0x00, 0x01, 0x01, 0x00});
  std::vector<Run> runs;
  REQUIRE(decode_runs(list, runs));
  REQUIRE(runs.size() == 4);
  CHECK(runs[0].lcn == 0x5634);
  CHECK(runs[0].clusters == 0x18);
  CHECK(runs[1].lcn == 0x5634 - 16);
  CHECK(runs[1].clusters == 0x10);
  CHECK(runs[2].sparse());
  CHECK(runs[2].clusters == 5);
  CHECK(runs[3].lcn == 0x5634 - 16 + 1);
  CHECK(runs[3].clusters == 0x100);

  std::vector<Run> cut;
  CHECK_FALSE(decode_runs(bytes_of({0x21, 0x18, 0x34}), cut));
  std::vector<Run> no_end;
  CHECK_FALSE(decode_runs(bytes_of({0x11, 0x01, 0x01}), no_end));
}

TEST_CASE("resident data: the size from the record, allocated rounded up to 8 bytes") {
  const std::vector<std::byte> record =
      RecordBuilder()
          .standard_information(111, 222)
          .file_name(reference(5, 5), u"a.txt", NameSpace::win32, 999'999)
          .resident_data(13)
          .build();
  std::vector<std::byte> copy = record;
  RecordFacts facts;
  ParseOutput out;
  REQUIRE(read_record(copy, 30, facts, out) == RecordStatus::ok);
  CHECK(facts.has_data);
  CHECK(facts.data_resident);
  CHECK(facts.logical == 13);  // not the stale size of $FILE_NAME
  CHECK(facts.allocated == 16);
  CHECK(facts.created == 111);
  CHECK(facts.modified == 222);
  CHECK(facts.base == 30);
  CHECK(facts.link_count == 1);
}

TEST_CASE("non-resident data: data size and allocated size; compressed size when compressed") {
  std::vector<std::byte> plain = RecordBuilder()
                                     .file_name(reference(5, 5), u"big.bin", NameSpace::win32)
                                     .non_resident(AttributeType::data, {},
                                                   {.last_vcn = 2,
                                                    .allocated = 12288,
                                                    .size = 10000,
                                                    .runs = bytes_of({0x11, 0x03, 0x40, 0x00})})
                                     .build();
  RecordFacts facts;
  ParseOutput out;
  REQUIRE(read_record(plain, 31, facts, out) == RecordStatus::ok);
  CHECK_FALSE(facts.data_resident);
  CHECK(facts.logical == 10000);
  CHECK(facts.allocated == 12288);

  std::vector<std::byte> compressed = RecordBuilder()
                                          .non_resident(AttributeType::data, {},
                                                        {.last_vcn = 15,
                                                         .allocated = 65536,
                                                         .size = 60000,
                                                         .compressed = 8192,
                                                         .flags = 0x0001})
                                          .build();
  REQUIRE(read_record(compressed, 32, facts, out) == RecordStatus::ok);
  CHECK(facts.logical == 60000);
  CHECK(facts.allocated == 8192);

  std::vector<std::byte> sparse = RecordBuilder()
                                      .non_resident(AttributeType::data, {},
                                                    {.last_vcn = 255,
                                                     .allocated = 1 << 20,
                                                     .size = 1 << 20,
                                                     .compressed = 4096,
                                                     .flags = 0x8000})
                                      .build();
  REQUIRE(read_record(sparse, 33, facts, out) == RecordStatus::ok);
  CHECK(facts.allocated == 4096);
}

TEST_CASE("a DOS name is left out, so a file with a short name has one link") {
  std::vector<std::byte> record =
      RecordBuilder()
          .header(1, 2, true, false)
          .file_name(reference(5, 5), u"LONGNA~1.TXT", NameSpace::dos)
          .file_name(reference(5, 5), u"long name.txt", NameSpace::win32)
          .file_name(reference(36, 1), u"SHORT.TXT", NameSpace::win32_and_dos)
          .build();
  RecordFacts facts;
  ParseOutput out;
  REQUIRE(read_record(record, 40, facts, out) == RecordStatus::ok);
  CHECK(facts.names == 3);
  CHECK(facts.dos_names == 1);
  REQUIRE(out.names.size() == 2);
  CHECK(name_of(out, out.names[0]) == u"long name.txt");
  CHECK(out.names[0].file == 40);
  CHECK(out.names[0].parent == reference(5, 5));
  CHECK(name_of(out, out.names[1]) == u"SHORT.TXT");
  CHECK(record_of(out.names[1].parent) == 36);
}

TEST_CASE("named streams, the folder index and reparse tags are read apart") {
  std::vector<std::byte> record =
      RecordBuilder()
          .header(3, 1, true, true)
          .file_name(reference(5, 5), u"folder", NameSpace::posix)
          .resident_data(20, u"Zone.Identifier")
          .non_resident(AttributeType::data, u"big",
                        {.last_vcn = 0, .allocated = 4096, .size = 3000})
          .non_resident(AttributeType::index_allocation, u"$I30",
                        {.last_vcn = 1, .allocated = 8192, .size = 8192})
          .reparse(0xA0000003)
          .build();
  RecordFacts facts;
  ParseOutput out;
  REQUIRE(read_record(record, 50, facts, out) == RecordStatus::ok);
  CHECK(facts.directory);
  CHECK_FALSE(facts.has_data);
  CHECK(facts.streams == 2);
  CHECK(facts.stream_logical == 3020);
  CHECK(facts.stream_allocated == 4096 + 24);
  CHECK(facts.index_allocated == 8192);
  CHECK(facts.has_reparse);
  CHECK(facts.reparse_tag == 0xA0000003);
  CHECK(facts.sequence == 3);
}

TEST_CASE("a record not in use and an attribute that runs past the record") {
  std::vector<std::byte> free_record = RecordBuilder().header(2, 0, false, false).build();
  RecordFacts facts;
  ParseOutput out;
  CHECK(read_record(free_record, 60, facts, out) == RecordStatus::free);
  CHECK_FALSE(facts.in_use);

  std::vector<std::byte> bad = RecordBuilder().resident_data(8).build();
  // The length of the first attribute ($DATA at offset 0x38) now runs past the used size.
  const std::uint32_t length = 4000;
  std::vector<std::byte> fixed = bad;
  REQUIRE(apply_fixup(fixed) == FixupResult::ok);
  std::memcpy(fixed.data() + 0x38 + 4, &length, 4);
  CHECK(parse_record(fixed, 61, facts, out) == RecordStatus::bad_attribute);
}

TEST_CASE("an extension record names its base record") {
  std::vector<std::byte> record = RecordBuilder()
                                      .header(1, 0, true, false, reference(70, 4))
                                      .file_name(reference(5, 5), u"second", NameSpace::win32)
                                      .build();
  RecordFacts facts;
  ParseOutput out;
  REQUIRE(read_record(record, 71, facts, out) == RecordStatus::ok);
  CHECK(facts.base == 70);
  CHECK(facts.number == 71);
  REQUIRE(out.names.size() == 1);
  CHECK(out.names[0].file == 70);
}

TEST_CASE("an attribute list and the runs of the unnamed data") {
  const test::ListItem items[] = {
      {.type = AttributeType::data, .start_vcn = 0, .record = 0},
      {.type = AttributeType::data, .start_vcn = 8, .record = reference(17, 1)}};
  std::vector<std::byte> record = RecordBuilder()
                                      .attribute_list(items)
                                      .non_resident(AttributeType::data, {},
                                                    {.last_vcn = 7,
                                                     .allocated = 1 << 20,
                                                     .size = 1 << 20,
                                                     .runs = bytes_of({0x11, 0x08, 0x20, 0x00})})
                                      .build();
  REQUIRE(apply_fixup(record) == FixupResult::ok);
  RecordFacts facts;
  ParseOutput out;
  DataRuns runs;
  std::vector<ListEntry> list;
  REQUIRE(parse_record(record, 0, facts, out, &runs, &list) == RecordStatus::ok);
  CHECK(facts.has_attribute_list);
  REQUIRE(list.size() == 2);
  CHECK(list[1].start_vcn == 8);
  CHECK(record_of(list[1].record) == 17);
  REQUIRE(runs.runs.size() == 1);
  CHECK(runs.runs[0].lcn == 0x20);
  CHECK(runs.data_size == 1 << 20);
}

// The first eight clusters of $MFT contain records 0 through 31. Record 24
// describes the next four clusters. The optional external list has its own run.
struct SplitMft {
  static constexpr std::uint64_t root = reference(0, 7);
  static constexpr std::uint64_t size = 12 * 4096;
  test::ListItem items[2]{{.record = root}, {.start_vcn = 8, .record = reference(24, 9)}};
  test::NonResident list{.allocated = 4096, .size = 64, .runs = bytes_of({0x11, 1, 18, 0})};
  test::NonResident tail{.start_vcn = 8, .last_vcn = 11, .runs = bytes_of({0x11, 4, 14, 0})};
  std::uint64_t base = root;
  bool resident = false;
  bool read_list = false;
  bool truncated = false;
  bool split_list = false;
  std::uint16_t tail_sequence = 9;

  auto locate() {
    const Geometry geometry{.valid_length = size, .total_clusters = 300, .mft_start_lcn = 2};
    std::vector<std::byte> volume(geometry.total_clusters * geometry.cluster_size);
    RecordBuilder first;
    first.header(7, 1, true, false);
    if (resident) {
      first.attribute_list(items);
    } else {
      first.non_resident(AttributeType::attribute_list, {}, list);
      std::vector<test::ListItem> entries;
      if (split_list)
        entries.resize(127, {.type = AttributeType::standard_information, .record = root});
      entries.push_back(items[0]);
      entries.push_back(items[1]);
      const auto bytes = test::attribute_list_bytes(entries);
      if (split_list) {
        std::memcpy(volume.data() + 18 * 4096, bytes.data(), 4096);
        std::memcpy(volume.data() + 24 * 4096, bytes.data() + 4096, bytes.size() - 4096);
      } else {
        std::memcpy(volume.data() + 18 * 4096, bytes.data(), bytes.size());
      }
    }
    const auto record0 =
        first
            .non_resident(
                AttributeType::data, {},
                {.last_vcn = 7, .allocated = size, .size = size, .runs = bytes_of({0x11, 8, 2, 0})})
            .build();
    const auto extension = RecordBuilder()
                               .header(tail_sequence, 0, true, false, base)
                               .non_resident(AttributeType::data, {}, tail)
                               .build();
    std::memcpy(volume.data() + 2 * 4096, record0.data(), record0.size());
    std::memcpy(volume.data() + 2 * 4096 + 24 * 1024, extension.data(), extension.size());
    return locate_mft(
        geometry,
        [&](std::uint64_t at, std::span<std::byte> out) -> std::expected<void, std::string> {
          REQUIRE(reinterpret_cast<std::uintptr_t>(out.data()) % 4096 == 0);
          REQUIRE(at % geometry.sector_size == 0);
          REQUIRE(out.size() % geometry.sector_size == 0);
          REQUIRE(at <= volume.size());
          REQUIRE(out.size() <= volume.size() - at);
          if (at == 18 * 4096) {
            read_list = true;
            if (truncated) return std::unexpected("short read");
          }
          std::memcpy(out.data(), volume.data() + at, out.size());
          return {};
        });
  }
};

TEST_CASE("a split MFT follows resident and external attribute lists") {
  for (const bool resident : {false, true}) {
    CAPTURE(resident);
    SplitMft disk;
    disk.resident = resident;
    const auto location = disk.locate();
    REQUIRE(location);
    CHECK(location->attribute_list);
    CHECK(location->nonresident_list == !resident);
    CHECK(disk.read_list == !resident);
    CHECK(location->data_size == SplitMft::size);
    REQUIRE(location->extents.size() == 2);
    const auto& first = location->extents.front();
    const auto& tail = location->extents.back();
    CHECK(first.vcn == 0);
    CHECK(first.lcn == 2);
    CHECK(first.clusters == 8);
    CHECK(tail.vcn == 8);
    CHECK(tail.lcn == 14);
    CHECK(tail.clusters == 4);
  }
}

TEST_CASE("a split MFT decodes only the list value when initialized storage is rounded up") {
  SplitMft disk;
  disk.list.valid_size = 4096;
  const auto located = disk.locate();
  REQUIRE(located);
  CHECK(located->nonresident_list);
  CHECK(located->extents.size() == 2);
}

TEST_CASE("a split MFT follows an attribute list split across nonadjacent runs") {
  SplitMft disk;
  disk.split_list = true;
  disk.list = {.last_vcn = 1,
               .allocated = 8192,
               .size = 4096 + 32,
               .runs = bytes_of({0x11, 1, 18, 0x11, 1, 6, 0})};
  const auto located = disk.locate();
  REQUIRE(located);
  REQUIRE(located->extents.size() == 2);
  CHECK(located->extents[1].lcn == 14);
}

TEST_CASE("a split MFT rejects invalid external list storage") {
  SplitMft disk;
  SECTION("short volume read") { disk.truncated = true; }
  SECTION("partial list entry") { disk.list.size = 63; }
  SECTION("uninitialized list bytes") { disk.list.valid_size = 63; }
  SECTION("initialized bytes beyond allocation") { disk.list.valid_size = 4097; }
  SECTION("sparse list run") { disk.list.runs = bytes_of({0x01, 1, 0}); }
  SECTION("list outside the volume") { disk.list.runs = bytes_of({0x21, 1, 0x2c, 1, 0}); }
  SECTION("list over one MiB is rejected before reading it") {
    disk.list = {.last_vcn = 256,
                 .allocated = 257 * 4096,
                 .size = 1024 * 1024 + 32,
                 .runs = bytes_of({0x12, 1, 1, 18, 0})};
    CHECK_FALSE(disk.locate());
    CHECK_FALSE(disk.read_list);
    return;
  }
  CHECK_FALSE(disk.locate());
}

TEST_CASE("a split MFT requires matching references and distinct extents") {
  SplitMft disk;
  SECTION("wrong base file") { disk.base = reference(1, 7); }
  SECTION("wrong sequence of record zero") { disk.base = reference(0, 8); }
  SECTION("missing base reference") { disk.base = 0; }
  SECTION("stale first list entry") { disk.items[0].record = reference(0, 6); }
  SECTION("stale extension sequence") { disk.items[1].record = reference(24, 10); }
  SECTION("missing extension sequence") {
    disk.items[1].record = reference(24, 0);
    disk.tail_sequence = 0;
  }
  SECTION("list and data disagree on VCN") { disk.items[1].start_vcn = 7; }
  SECTION("gap in the MFT stream") {
    disk.items[1].start_vcn = 9;
    disk.tail.start_vcn = 9;
    disk.tail.last_vcn = 12;
  }
  SECTION("physical data extents overlap") { disk.tail.runs = bytes_of({0x11, 4, 9, 0}); }
  SECTION("data overlaps its external attribute list") {
    disk.tail.runs = bytes_of({0x11, 4, 15, 0});
  }
  CHECK_FALSE(disk.locate());
}

}  // namespace
}  // namespace maior::mft
