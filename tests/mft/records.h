#pragma once

// Builds NTFS file records in memory, laid out as NTFS writes them, for the MFT parser tests.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "mft/ntfs.h"

namespace maior::test {

[[nodiscard]] constexpr std::uint64_t reference(std::uint64_t record, std::uint16_t sequence) {
  return (std::uint64_t{sequence} << 48) | record;
}

struct NonResident {
  std::uint64_t start_vcn = 0;
  std::uint64_t last_vcn = 0;
  std::uint64_t allocated = 0;
  std::uint64_t size = 0;
  std::optional<std::uint64_t> compressed;  // writes the compressed size field
  std::uint16_t flags = 0;                  // 0x0001 compressed, 0x8000 sparse
  std::vector<std::byte> runs{std::byte{0}};
  std::optional<std::uint64_t> valid_size;  // defaults to the data size
};

struct ListItem {
  mft::AttributeType type = mft::AttributeType::data;
  std::uint64_t start_vcn = 0;
  std::uint64_t record = 0;  // file reference
};

[[nodiscard]] std::vector<std::byte> attribute_list_bytes(std::span<const ListItem> items);

class RecordBuilder {
 public:
  explicit RecordBuilder(std::uint32_t size = 1024);

  // Header fields; `base` is the file reference of the base record (0 for a base record).
  RecordBuilder& header(std::uint16_t sequence, std::uint16_t link_count, bool in_use,
                        bool directory, std::uint64_t base = 0);
  RecordBuilder& standard_information(std::int64_t created, std::int64_t modified);
  RecordBuilder& file_name(std::uint64_t parent, std::u16string_view name, mft::NameSpace space,
                           std::uint64_t stale_size = 0);
  RecordBuilder& resident(mft::AttributeType type, std::u16string_view name,
                          std::span<const std::byte> value);
  RecordBuilder& resident_data(std::size_t length, std::u16string_view name = {});
  RecordBuilder& non_resident(mft::AttributeType type, std::u16string_view name,
                              const NonResident& attribute);
  RecordBuilder& attribute_list(std::span<const ListItem> items);
  RecordBuilder& reparse(std::uint32_t tag);

  // Ends the attributes and protects the record with the update sequence `usn`.
  [[nodiscard]] std::vector<std::byte> build(std::uint16_t usn = 0x0BAD) const;

 private:
  void append(std::span<const std::byte> attribute);

  std::uint32_t size_;
  std::vector<std::byte> bytes_;
  std::size_t used_;
};

// A record that was never used: zero bytes, no signature.
[[nodiscard]] std::vector<std::byte> empty_record(std::uint32_t size = 1024);

}  // namespace maior::test
