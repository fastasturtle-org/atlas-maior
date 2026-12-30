#include "scan/attr_buffer.h"

#include <sys/stat.h>
#include <sys/vnode.h>

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace maior::os {
namespace {

// Builds one packed entry with the error, name, device and object type attributes, and the two
// times if asked.
class EntryBuilder {
 public:
  explicit EntryBuilder(std::string_view name) : name_(name) {}

  std::vector<std::byte> build() const {
    std::vector<std::byte> bytes;
    append<std::uint32_t>(bytes, 0);
    attribute_set_t returned{};
    returned.commonattr = ATTR_CMN_ERROR | ATTR_CMN_NAME | ATTR_CMN_DEVID | ATTR_CMN_OBJTYPE;
    if (times_) returned.commonattr |= ATTR_CMN_CRTIME | ATTR_CMN_MODTIME;
    append(bytes, returned);
    append<std::uint32_t>(bytes, 0);
    const std::size_t field = bytes.size();
    const std::size_t time_bytes = times_ ? 2 * sizeof(timespec) : 0;
    const std::size_t name_start =
        field + sizeof(attrreference_t) + 2 * sizeof(std::uint32_t) + time_bytes;
    append(bytes, attrreference_t{.attr_dataoffset = static_cast<std::int32_t>(name_start - field),
                                  .attr_length = name_length_});
    append<std::uint32_t>(bytes, 7);
    append<std::uint32_t>(bytes, VREG);
    if (times_) {
      append(bytes, timespec{.tv_sec = times_->first, .tv_nsec = 5});
      append(bytes, timespec{.tv_sec = times_->second, .tv_nsec = 999'999'999});
    }
    for (const char c : name_) bytes.push_back(static_cast<std::byte>(c));
    bytes.push_back(std::byte{0});
    const auto total = static_cast<std::uint32_t>(bytes.size());
    std::memcpy(bytes.data(), &total, sizeof(total));
    return bytes;
  }

  EntryBuilder& name_length(std::uint32_t length) {
    name_length_ = length;
    return *this;
  }

  EntryBuilder& times(std::int64_t created, std::int64_t modified) {
    times_ = std::pair(created, modified);
    return *this;
  }

 private:
  template <class T>
  static void append(std::vector<std::byte>& bytes, const T& value) {
    const auto* p = reinterpret_cast<const std::byte*>(&value);
    bytes.insert(bytes.end(), p, p + sizeof(T));
  }

  std::string_view name_;
  std::uint32_t name_length_ = static_cast<std::uint32_t>(name_.size() + 1);
  std::optional<std::pair<std::int64_t, std::int64_t>> times_;
};

TEST_CASE("a packed entry is parsed") {
  const auto bytes = EntryBuilder("hello").build();
  const auto raw = parse_entry(bytes);
  REQUIRE(raw);
  CHECK_FALSE(raw->error);
  CHECK(raw->name == "hello");
  CHECK(raw->dev == 7);
  CHECK(raw->object_type == VREG);
  CHECK_FALSE(raw->file_id);
}

TEST_CASE("the times come between the object type and the file id") {
  const auto bytes = EntryBuilder("hello").times(1'000'000'000, 1'700'000'000).build();
  const auto raw = parse_entry(bytes);
  REQUIRE(raw);
  CHECK(raw->name == "hello");
  CHECK(raw->object_type == VREG);
  REQUIRE(raw->created);
  REQUIRE(raw->modified);
  CHECK(raw->created->tv_sec == 1'000'000'000);
  CHECK(raw->modified->tv_sec == 1'700'000'000);
  CHECK(raw->modified->tv_nsec == 999'999'999);
  CHECK_FALSE(EntryBuilder("hello").build().size() == bytes.size());
}

TEST_CASE("a cut entry is rejected") {
  const auto bytes = EntryBuilder("hello").times(1, 2).build();
  for (std::size_t size = 0; size < bytes.size(); ++size) {
    INFO(size);
    CHECK_FALSE(parse_entry(std::span(bytes).first(size)));
  }
}

TEST_CASE("a name outside the entry is rejected") {
  const auto bytes = EntryBuilder("hello").name_length(100).build();
  CHECK_FALSE(parse_entry(bytes));
}

TEST_CASE("a name without a NUL byte is not returned") {
  const auto bytes = EntryBuilder("hello").name_length(5).build();
  const auto raw = parse_entry(bytes);
  REQUIRE(raw);
  CHECK_FALSE(raw->name);
}

TEST_CASE("a missing attribute is detected") {
  RawEntry raw{
      .name = "x",
      .dev = 1,
      .object_type = VREG,
      .file_id = 2,
      .link_count = 1,
      .data_length = 3,
  };
  CHECK_FALSE(complete_entry(raw));
  raw.file_allocated = 4096;
  const auto entry = complete_entry(raw);
  REQUIRE(entry);
  CHECK(entry->kind == Kind::file);
  CHECK(entry->allocated == 4096);
  CHECK(entry->logical == 3);
  CHECK(entry->created == kNoTime);
  CHECK(entry->modified == kNoTime);
}

TEST_CASE("only complete clone evidence can reduce the data allocation") {
  RawEntry raw{.name = "copy",
               .dev = 1,
               .object_type = VREG,
               .file_id = 17,
               .link_count = 1,
               .file_allocated = 8192,
               .data_length = 1000,
               .data_allocated = 4096,
               .real_dev = 42,
               .clone_id = 99,
               .ext_flags = EF_MAY_SHARE_BLOCKS,
               .clone_refs = 2};
  REQUIRE(complete_entry(raw));
  CHECK(complete_entry(raw)->clone.id == 0);
  raw.ext_flags = EF_MAY_SHARE_BLOCKS | EF_SHARES_ALL_BLOCKS;
  CHECK(complete_entry(raw)->clone == Clone{99, 4096, 42, 2});
  raw.clone_refs = 1;
  CHECK(complete_entry(raw)->clone.id == 0);
  raw.clone_refs = 2;
  raw.data_allocated = 16384;
  CHECK(complete_entry(raw)->clone.id == 0);
  raw.data_allocated = 4096;
  raw.real_dev.reset();
  CHECK(complete_entry(raw)->clone.id == 0);
}

TEST_CASE("an entry takes its times, cut to 32 bits") {
  RawEntry raw{
      .name = "x",
      .dev = 1,
      .object_type = VREG,
      .created = timespec{.tv_sec = -5, .tv_nsec = 0},
      .modified = timespec{.tv_sec = 1'700'000'000, .tv_nsec = 900'000'000},
      .file_id = 2,
      .link_count = 1,
      .file_allocated = 0,
      .data_length = 0,
  };
  const auto entry = complete_entry(raw);
  REQUIRE(entry);
  CHECK(entry->created == 0);
  CHECK(entry->modified == 1'700'000'000);
}

TEST_CASE("a directory entry needs its mount status") {
  RawEntry raw{
      .name = "d",
      .dev = 1,
      .object_type = VDIR,
      .file_id = 2,
      .dir_allocated = 0,
  };
  CHECK_FALSE(complete_entry(raw));
  raw.mount_status = DIR_MNTSTATUS_MNTPOINT;
  const auto entry = complete_entry(raw);
  REQUIRE(entry);
  CHECK(entry->kind == Kind::dir);
  CHECK(entry->mount_point);
}

}  // namespace
}  // namespace maior::os
