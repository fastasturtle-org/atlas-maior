#pragma once

// The on-disk format of NTFS file records, read from bytes: no system call here, so the parser
// can be tested on records built in memory.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace maior::mft {

// A file reference: the record number in the low 48 bits, the sequence number in the high 16.
inline constexpr std::uint64_t kRecordMask = 0x0000'FFFF'FFFF'FFFF;
[[nodiscard]] constexpr std::uint64_t record_of(std::uint64_t reference) {
  return reference & kRecordMask;
}
[[nodiscard]] constexpr std::uint16_t sequence_of(std::uint64_t reference) {
  return static_cast<std::uint16_t>(reference >> 48);
}

inline constexpr std::uint64_t kRootRecord = 5;
inline constexpr std::uint64_t kExtendRecord = 11;
// Records below this number are the metadata files of the volume ($MFT, $LogFile, ...).
inline constexpr std::uint64_t kFirstUserRecord = 24;

// The fixup protects each 512-byte block of a record, whatever the sector size.
inline constexpr std::size_t kFixupBlock = 512;

enum class AttributeType : std::uint32_t {
  standard_information = 0x10,
  attribute_list = 0x20,
  file_name = 0x30,
  data = 0x80,
  index_root = 0x90,
  index_allocation = 0xA0,
  reparse_point = 0xC0,
  end = 0xFFFF'FFFF,
};

enum class NameSpace : std::uint8_t { posix = 0, win32 = 1, dos = 2, win32_and_dos = 3 };

// One run of a run list: `clusters` clusters at `lcn`, or a hole (sparse) when lcn is -1.
struct Run {
  std::int64_t lcn = -1;
  std::uint64_t clusters = 0;
  [[nodiscard]] bool sparse() const { return lcn < 0; }
};

// Decodes a run list up to its 0 byte. False when the list is cut or a field is too long.
[[nodiscard]] bool decode_runs(std::span<const std::byte> bytes, std::vector<Run>& runs);

// Checks the "FILE" signature and the update sequence of each 512-byte block, and puts the saved
// bytes back. False on a bad signature, a bad array or a torn write (a block that does not end
// in the update sequence number).
enum class FixupResult { ok, not_a_record, torn };
[[nodiscard]] FixupResult apply_fixup(std::span<std::byte> record);

struct NameRef {
  std::uint64_t file = 0;    // base record of the file that has the name
  std::uint64_t parent = 0;  // file reference of the folder
  std::uint32_t offset = 0;  // in the name pool of the parse output
  std::uint16_t length = 0;  // UTF-16 code units
  NameSpace space = NameSpace::posix;
};

// What one record says. An extension record says it for its base record (`base`).
struct RecordFacts {
  std::uint64_t number = 0;
  std::uint64_t base = 0;  // record number of the base record; equal to number for a base record
  std::uint64_t base_reference = 0;  // full identity, including the sequence of record zero
  std::uint16_t sequence = 0;
  std::uint16_t link_count = 0;
  bool in_use = false;
  bool directory = false;
  bool has_attribute_list = false;
  // The unnamed $DATA: sizes from its segment that starts at VCN 0.
  bool has_data = false;
  bool data_resident = false;
  std::uint64_t logical = 0;
  std::uint64_t allocated = 0;
  // Named $DATA streams (alternate data streams), from their segments at VCN 0.
  std::uint32_t streams = 0;
  std::uint64_t stream_logical = 0;
  std::uint64_t stream_allocated = 0;
  // $INDEX_ALLOCATION named $I30: the index of a folder.
  std::uint64_t index_allocated = 0;
  std::uint32_t reparse_tag = 0;
  bool has_reparse = false;
  std::int64_t created = 0;  // 100 ns ticks since 1601, from $STANDARD_INFORMATION
  std::int64_t modified = 0;
  std::int64_t usn = 0;
  std::uint32_t names = 0;       // names of all spaces in this record
  std::uint32_t dos_names = 0;   // names left out: only the DOS name of a file
  std::uint64_t dos_parent = 0;  // for diagnosing a single matching short name
};

// Names of many records; the names themselves in one pool.
struct ParseOutput {
  std::vector<NameRef> names;
  std::u16string pool;
};

// One segment of the file table or of its attribute list.
struct DataRuns {
  std::uint64_t start_vcn = 0;
  std::uint64_t last_vcn = 0;
  std::vector<Run> runs;
  std::uint64_t data_size = 0;  // only in the segment at VCN 0
  std::uint64_t initialized = 0;
  std::uint64_t allocated = 0;
};

// One entry of an $ATTRIBUTE_LIST.
struct ListEntry {
  AttributeType type = AttributeType::end;
  std::uint64_t start_vcn = 0;
  std::uint64_t record = 0;  // file reference of the record that holds the attribute
  bool named = false;
};

enum class RecordStatus { ok, free, not_a_record, torn, bad_attribute };

// Parses one record after apply_fixup. Names other than DOS-only names go to `out`. With `runs`,
// the run list of the unnamed $DATA goes there. A resident list populates `list`,
// a nonresident one populates `list_runs` for a separate, bounded read.
[[nodiscard]] RecordStatus parse_record(std::span<const std::byte> record, std::uint64_t number,
                                        RecordFacts& facts, ParseOutput& out,
                                        DataRuns* runs = nullptr,
                                        std::vector<ListEntry>* list = nullptr,
                                        DataRuns* list_runs = nullptr);

// Fixup, then parse.
[[nodiscard]] RecordStatus read_record(std::span<std::byte> record, std::uint64_t number,
                                       RecordFacts& facts, ParseOutput& out);

// Decodes the entries of an $ATTRIBUTE_LIST value.
[[nodiscard]] bool decode_attribute_list(std::span<const std::byte> value,
                                         std::vector<ListEntry>& entries);

}  // namespace maior::mft
