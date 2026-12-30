#include "mft/records.h"

#include <cstring>

namespace maior::test {
namespace {

template <class T>
void put(std::vector<std::byte>& bytes, std::size_t offset, T value) {
  if (bytes.size() < offset + sizeof(T)) bytes.resize(offset + sizeof(T));
  std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

void put_name(std::vector<std::byte>& bytes, std::size_t offset, std::u16string_view name) {
  if (bytes.size() < offset + 2 * name.size()) bytes.resize(offset + 2 * name.size());
  std::memcpy(bytes.data() + offset, name.data(), 2 * name.size());
}

std::size_t align8(std::size_t value) { return (value + 7) / 8 * 8; }

constexpr std::size_t kSequenceArray = 0x30;

}  // namespace

RecordBuilder::RecordBuilder(std::uint32_t size) : size_(size), bytes_(size) {
  std::memcpy(bytes_.data(), "FILE", 4);
  const auto count = static_cast<std::uint16_t>(size / mft::kFixupBlock + 1);
  put<std::uint16_t>(bytes_, 4, kSequenceArray);
  put<std::uint16_t>(bytes_, 6, count);
  used_ = align8(kSequenceArray + 2 * count);
  put<std::uint16_t>(bytes_, 20, static_cast<std::uint16_t>(used_));
  put<std::uint32_t>(bytes_, 28, size);
  header(1, 1, true, false);
}

RecordBuilder& RecordBuilder::header(std::uint16_t sequence, std::uint16_t link_count, bool in_use,
                                     bool directory, std::uint64_t base) {
  put<std::uint16_t>(bytes_, 16, sequence);
  put<std::uint16_t>(bytes_, 18, link_count);
  put<std::uint16_t>(bytes_, 22,
                     static_cast<std::uint16_t>((in_use ? 1 : 0) | (directory ? 2 : 0)));
  put<std::uint64_t>(bytes_, 32, base);
  return *this;
}

void RecordBuilder::append(std::span<const std::byte> attribute) {
  std::memcpy(bytes_.data() + used_, attribute.data(), attribute.size());
  used_ += attribute.size();
}

RecordBuilder& RecordBuilder::resident(mft::AttributeType type, std::u16string_view name,
                                       std::span<const std::byte> value) {
  std::vector<std::byte> attribute;
  const std::size_t value_offset = align8(24 + 2 * name.size());
  const std::size_t length = align8(value_offset + value.size());
  attribute.resize(length);
  put<std::uint32_t>(attribute, 0, static_cast<std::uint32_t>(type));
  put<std::uint32_t>(attribute, 4, static_cast<std::uint32_t>(length));
  put<std::uint8_t>(attribute, 8, 0);
  put<std::uint8_t>(attribute, 9, static_cast<std::uint8_t>(name.size()));
  put<std::uint16_t>(attribute, 10, 24);
  put<std::uint32_t>(attribute, 16, static_cast<std::uint32_t>(value.size()));
  put<std::uint16_t>(attribute, 20, static_cast<std::uint16_t>(value_offset));
  put_name(attribute, 24, name);
  if (!value.empty()) std::memcpy(attribute.data() + value_offset, value.data(), value.size());
  append(attribute);
  return *this;
}

RecordBuilder& RecordBuilder::standard_information(std::int64_t created, std::int64_t modified) {
  std::vector<std::byte> value(72);
  put<std::int64_t>(value, 64, 1024);
  put<std::int64_t>(value, 0, created);
  put<std::int64_t>(value, 8, modified);
  return resident(mft::AttributeType::standard_information, {}, value);
}

RecordBuilder& RecordBuilder::file_name(std::uint64_t parent, std::u16string_view name,
                                        mft::NameSpace space, std::uint64_t stale_size) {
  std::vector<std::byte> value(66);
  put<std::uint64_t>(value, 0, parent);
  put<std::uint64_t>(value, 40, stale_size);
  put<std::uint64_t>(value, 48, stale_size);
  put<std::uint8_t>(value, 64, static_cast<std::uint8_t>(name.size()));
  put<std::uint8_t>(value, 65, static_cast<std::uint8_t>(space));
  put_name(value, 66, name);
  return resident(mft::AttributeType::file_name, {}, value);
}

RecordBuilder& RecordBuilder::resident_data(std::size_t length, std::u16string_view name) {
  std::vector<std::byte> value(length, std::byte{0x5A});
  return resident(mft::AttributeType::data, name, value);
}

RecordBuilder& RecordBuilder::non_resident(mft::AttributeType type, std::u16string_view name,
                                           const NonResident& data) {
  const std::size_t header = data.compressed ? 72 : 64;
  const std::size_t runs_offset = align8(header + 2 * name.size());
  const std::size_t length = align8(runs_offset + data.runs.size());
  std::vector<std::byte> attribute(length);
  put<std::uint32_t>(attribute, 0, static_cast<std::uint32_t>(type));
  put<std::uint32_t>(attribute, 4, static_cast<std::uint32_t>(length));
  put<std::uint8_t>(attribute, 8, 1);
  put<std::uint8_t>(attribute, 9, static_cast<std::uint8_t>(name.size()));
  put<std::uint16_t>(attribute, 10, static_cast<std::uint16_t>(header));
  put<std::uint16_t>(attribute, 12, data.flags);
  put<std::uint64_t>(attribute, 16, data.start_vcn);
  put<std::uint64_t>(attribute, 24, data.last_vcn);
  put<std::uint16_t>(attribute, 32, static_cast<std::uint16_t>(runs_offset));
  put<std::uint64_t>(attribute, 40, data.allocated);
  put<std::uint64_t>(attribute, 48, data.size);
  put<std::uint64_t>(attribute, 56, data.valid_size.value_or(data.size));
  if (data.compressed) put<std::uint64_t>(attribute, 64, *data.compressed);
  put_name(attribute, header, name);
  std::memcpy(attribute.data() + runs_offset, data.runs.data(), data.runs.size());
  append(attribute);
  return *this;
}

std::vector<std::byte> attribute_list_bytes(std::span<const ListItem> items) {
  std::vector<std::byte> value;
  for (const ListItem& item : items) {
    const std::size_t at = value.size();
    value.resize(at + 32);
    put<std::uint32_t>(value, at, static_cast<std::uint32_t>(item.type));
    put<std::uint16_t>(value, at + 4, 32);
    put<std::uint8_t>(value, at + 7, 26);
    put<std::uint64_t>(value, at + 8, item.start_vcn);
    put<std::uint64_t>(value, at + 16, item.record);
  }
  return value;
}

RecordBuilder& RecordBuilder::attribute_list(std::span<const ListItem> items) {
  return resident(mft::AttributeType::attribute_list, {}, attribute_list_bytes(items));
}

RecordBuilder& RecordBuilder::reparse(std::uint32_t tag) {
  std::vector<std::byte> value(8);
  put<std::uint32_t>(value, 0, tag);
  return resident(mft::AttributeType::reparse_point, {}, value);
}

std::vector<std::byte> RecordBuilder::build(std::uint16_t usn) const {
  std::vector<std::byte> record = bytes_;
  put<std::uint32_t>(record, used_, 0xFFFF'FFFF);
  put<std::uint32_t>(record, 24, static_cast<std::uint32_t>(used_ + 8));
  // The update sequence: the last two bytes of each 512-byte block go to the array, the block
  // gets the sequence number in their place.
  put<std::uint16_t>(record, kSequenceArray, usn);
  for (std::size_t block = 0; block < size_ / mft::kFixupBlock; ++block) {
    const std::size_t end = (block + 1) * mft::kFixupBlock - 2;
    std::uint16_t saved = 0;
    std::memcpy(&saved, record.data() + end, 2);
    put<std::uint16_t>(record, kSequenceArray + 2 * (block + 1), saved);
    put<std::uint16_t>(record, end, usn);
  }
  return record;
}

std::vector<std::byte> empty_record(std::uint32_t size) { return std::vector<std::byte>(size); }

}  // namespace maior::test
