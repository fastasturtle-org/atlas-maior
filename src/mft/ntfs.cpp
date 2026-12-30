#include "mft/ntfs.h"

#include <cstring>
#include <limits>

namespace maior::mft {
namespace {

template <class T>
T read(std::span<const std::byte> bytes, std::size_t offset) {
  T value{};
  std::memcpy(&value, bytes.data() + offset, sizeof(T));
  return value;
}

template <class T>
void write(std::span<std::byte> bytes, std::size_t offset, T value) {
  std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

// Little-endian number of `size` bytes; signed numbers are sign-extended.
std::uint64_t unsigned_field(std::span<const std::byte> bytes, std::size_t offset,
                             std::size_t size) {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < size; ++i) {
    value |= std::uint64_t{std::to_integer<std::uint8_t>(bytes[offset + i])} << (8 * i);
  }
  return value;
}

std::int64_t signed_field(std::span<const std::byte> bytes, std::size_t offset, std::size_t size) {
  std::uint64_t value = unsigned_field(bytes, offset, size);
  if (size > 0 && size < 8 && (value >> (8 * size - 1)) != 0) value |= ~0ULL << (8 * size);
  return static_cast<std::int64_t>(value);
}

constexpr std::uint16_t kInUse = 0x0001;
constexpr std::uint16_t kDirectory = 0x0002;
constexpr std::uint16_t kCompressed = 0x0001;
constexpr std::uint16_t kSparse = 0x8000;

bool is_i30(std::span<const std::byte> record, std::size_t name_offset, std::size_t name_length) {
  constexpr char16_t kName[] = u"$I30";
  if (name_length != 4) return false;
  for (std::size_t i = 0; i < 4; ++i) {
    if (read<char16_t>(record, name_offset + 2 * i) != kName[i]) return false;
  }
  return true;
}

}  // namespace

bool decode_runs(std::span<const std::byte> bytes, std::vector<Run>& runs) {
  std::size_t at = 0;
  std::int64_t lcn = 0;
  while (true) {
    if (at >= bytes.size()) return false;
    const auto header = std::to_integer<std::uint8_t>(bytes[at]);
    if (header == 0) return true;
    const std::size_t length_size = header & 0x0F;
    const std::size_t offset_size = header >> 4;
    if (length_size == 0 || length_size > 8 || offset_size > 8) return false;
    if (at + 1 + length_size + offset_size > bytes.size()) return false;
    const std::uint64_t clusters = unsigned_field(bytes, at + 1, length_size);
    if (!clusters) return false;
    if (offset_size == 0) {
      runs.push_back({.lcn = -1, .clusters = clusters});
    } else {
      const auto delta = signed_field(bytes, at + 1 + length_size, offset_size);
      if (delta < -lcn || delta > std::numeric_limits<std::int64_t>::max() - lcn) return false;
      lcn += delta;
      runs.push_back({.lcn = lcn, .clusters = clusters});
    }
    at += 1 + length_size + offset_size;
  }
}

FixupResult apply_fixup(std::span<std::byte> record) {
  if (record.size() < kFixupBlock || record.size() % kFixupBlock != 0) {
    return FixupResult::not_a_record;
  }
  if (std::memcmp(record.data(), "FILE", 4) != 0) return FixupResult::not_a_record;
  const std::span<const std::byte> bytes = record;
  const auto offset = read<std::uint16_t>(bytes, 4);
  const auto count = read<std::uint16_t>(bytes, 6);
  const std::size_t blocks = record.size() / kFixupBlock;
  if (count != blocks + 1 || offset < 42 || offset % 2 != 0 ||
      std::size_t{offset} + 2 * std::size_t{count} > kFixupBlock - 2) {
    return FixupResult::not_a_record;
  }
  const auto number = read<std::uint16_t>(bytes, offset);
  for (std::size_t i = 0; i < blocks; ++i) {
    const std::size_t end = (i + 1) * kFixupBlock - 2;
    if (read<std::uint16_t>(bytes, end) != number) return FixupResult::torn;
  }
  for (std::size_t i = 0; i < blocks; ++i) {
    write(record, (i + 1) * kFixupBlock - 2, read<std::uint16_t>(bytes, offset + 2 * (i + 1)));
  }
  return FixupResult::ok;
}

static bool metadata_runs(std::span<const std::byte> attribute, DataRuns& runs) {
  if (!runs.runs.empty() || attribute.size() < 64 || read<std::uint16_t>(attribute, 12) != 0)
    return false;
  const auto offset = read<std::uint16_t>(attribute, 32);
  if (offset < 64 || offset >= attribute.size()) return false;
  runs.start_vcn = read<std::uint64_t>(attribute, 16);
  runs.last_vcn = read<std::uint64_t>(attribute, 24);
  if (!runs.start_vcn) {
    runs.allocated = read<std::uint64_t>(attribute, 40);
    runs.data_size = read<std::uint64_t>(attribute, 48);
    runs.initialized = read<std::uint64_t>(attribute, 56);
  }
  return decode_runs(attribute.subspan(offset), runs.runs) && !runs.runs.empty();
}

bool decode_attribute_list(std::span<const std::byte> value, std::vector<ListEntry>& entries) {
  std::size_t at = 0;
  while (at + 26 <= value.size()) {
    const auto length = read<std::uint16_t>(value, at + 4);
    if (length < 26 || length % 8 != 0 || at + length > value.size()) return false;
    const auto chars = std::to_integer<std::uint8_t>(value[at + 6]);
    const auto offset = std::to_integer<std::uint8_t>(value[at + 7]);
    if (chars && (offset < 26 || offset + 2 * chars > length)) return false;
    entries.push_back({.type = static_cast<AttributeType>(read<std::uint32_t>(value, at)),
                       .start_vcn = read<std::uint64_t>(value, at + 8),
                       .record = read<std::uint64_t>(value, at + 16),
                       .named = chars != 0});
    at += length;
  }
  return at == value.size();
}

RecordStatus parse_record(std::span<const std::byte> record, std::uint64_t number,
                          RecordFacts& facts, ParseOutput& out, DataRuns* runs,
                          std::vector<ListEntry>* list, DataRuns* list_runs) {
  facts = RecordFacts{.number = number, .base = number};
  if (record.size() < 48 || std::memcmp(record.data(), "FILE", 4) != 0) {
    return RecordStatus::not_a_record;
  }
  facts.sequence = read<std::uint16_t>(record, 16);
  facts.link_count = read<std::uint16_t>(record, 18);
  const auto flags = read<std::uint16_t>(record, 22);
  facts.in_use = (flags & kInUse) != 0;
  facts.directory = (flags & kDirectory) != 0;
  if (!facts.in_use) return RecordStatus::free;
  facts.base_reference = read<std::uint64_t>(record, 32);
  if (facts.base_reference) facts.base = record_of(facts.base_reference);
  const std::size_t used = read<std::uint32_t>(record, 24);
  if (used > record.size()) return RecordStatus::bad_attribute;

  std::size_t at = read<std::uint16_t>(record, 20);
  while (true) {
    if (at + 4 > used) return RecordStatus::bad_attribute;
    const auto type = static_cast<AttributeType>(read<std::uint32_t>(record, at));
    if (type == AttributeType::end) return RecordStatus::ok;
    if (at + 8 > used) return RecordStatus::bad_attribute;
    const std::size_t length = read<std::uint32_t>(record, at + 4);
    if (length < 24 || length % 8 != 0 || at + length > used) return RecordStatus::bad_attribute;
    const std::span<const std::byte> attribute = record.subspan(at, length);
    const bool non_resident = std::to_integer<std::uint8_t>(attribute[8]) != 0;
    const std::size_t name_length = std::to_integer<std::uint8_t>(attribute[9]);
    const std::size_t name_offset = read<std::uint16_t>(attribute, 10);
    const auto attribute_flags = read<std::uint16_t>(attribute, 12);
    if (name_length > 0 && name_offset + 2 * name_length > length) {
      return RecordStatus::bad_attribute;
    }
    std::span<const std::byte> value;
    std::uint64_t start_vcn = 0;
    std::uint64_t allocated_size = 0;
    std::uint64_t data_size = 0;
    std::uint64_t on_disk = 0;
    if (non_resident) {
      if (length < 64) return RecordStatus::bad_attribute;
      start_vcn = read<std::uint64_t>(attribute, 16);
      allocated_size = read<std::uint64_t>(attribute, 40);
      data_size = read<std::uint64_t>(attribute, 48);
      on_disk = allocated_size;
      // A compressed or sparse stream has the clusters it really uses after the three sizes.
      if ((attribute_flags & (kCompressed | kSparse)) != 0 && length >= 72) {
        on_disk = read<std::uint64_t>(attribute, 64);
      }
    } else {
      const std::size_t value_length = read<std::uint32_t>(attribute, 16);
      const std::size_t value_offset = read<std::uint16_t>(attribute, 20);
      if (value_offset + value_length > length) return RecordStatus::bad_attribute;
      value = attribute.subspan(value_offset, value_length);
    }

    switch (type) {
      case AttributeType::standard_information:
        if (!non_resident && value.size() >= 16) {
          facts.created = read<std::int64_t>(value, 0);
          facts.modified = read<std::int64_t>(value, 8);
          if (value.size() >= 72) facts.usn = read<std::int64_t>(value, 64);
        }
        break;
      case AttributeType::attribute_list:
        if (list) {
          if (facts.has_attribute_list || name_length || attribute_flags)
            return RecordStatus::bad_attribute;
          if (non_resident) {
            if (!list_runs || !metadata_runs(attribute, *list_runs))
              return RecordStatus::bad_attribute;
          } else if (!decode_attribute_list(value, *list)) {
            return RecordStatus::bad_attribute;
          }
        }
        facts.has_attribute_list = true;
        break;
      case AttributeType::file_name: {
        if (non_resident || value.size() < 66) return RecordStatus::bad_attribute;
        const std::size_t chars = std::to_integer<std::uint8_t>(value[64]);
        const auto space = static_cast<NameSpace>(std::to_integer<std::uint8_t>(value[65]));
        if (chars == 0 || 66 + 2 * chars > value.size() || space > NameSpace::win32_and_dos ||
            out.pool.size() > UINT32_MAX - chars)
          return RecordStatus::bad_attribute;
        ++facts.names;
        // The short name of a file that also has a long name: not a link of its own.
        if (space == NameSpace::dos) {
          ++facts.dos_names;
          facts.dos_parent = read<std::uint64_t>(value, 0);
          break;
        }
        NameRef name{.file = facts.base,
                     .parent = read<std::uint64_t>(value, 0),
                     .offset = static_cast<std::uint32_t>(out.pool.size()),
                     .length = static_cast<std::uint16_t>(chars),
                     .space = space};
        out.pool.resize(out.pool.size() + chars);
        std::memcpy(out.pool.data() + name.offset, value.data() + 66, 2 * chars);
        out.names.push_back(name);
        break;
      }
      case AttributeType::data: {
        const bool first = !non_resident || start_vcn == 0;
        const std::uint64_t logical = non_resident ? data_size : value.size();
        // A resident stream lives in the record. The listing gives it an allocation of its size
        // rounded up to 8 bytes; the same here, so the two can be compared.
        const std::uint64_t allocated = non_resident ? on_disk : (value.size() + 7) / 8 * 8;
        if (name_length == 0) {
          if (first) {
            facts.has_data = true;
            facts.data_resident = !non_resident;
            facts.logical = logical;
            facts.allocated = allocated;
          }
          if (runs && (!non_resident || !metadata_runs(attribute, *runs)))
            return RecordStatus::bad_attribute;
        } else if (first) {
          ++facts.streams;
          facts.stream_logical += logical;
          facts.stream_allocated += allocated;
        }
        break;
      }
      case AttributeType::index_allocation:
        if (non_resident && start_vcn == 0 && is_i30(attribute, name_offset, name_length)) {
          facts.index_allocated = allocated_size;
        }
        break;
      case AttributeType::reparse_point:
        facts.has_reparse = true;
        if (!non_resident && value.size() >= 4) facts.reparse_tag = read<std::uint32_t>(value, 0);
        break;
      default:
        break;
    }
    at += length;
  }
}

RecordStatus read_record(std::span<std::byte> record, std::uint64_t number, RecordFacts& facts,
                         ParseOutput& out) {
  switch (apply_fixup(record)) {
    case FixupResult::ok:
      return parse_record(record, number, facts, out);
    case FixupResult::torn:
      facts = RecordFacts{.number = number, .base = number};
      return RecordStatus::torn;
    case FixupResult::not_a_record:
      break;
  }
  facts = RecordFacts{.number = number, .base = number};
  return RecordStatus::not_a_record;
}

}  // namespace maior::mft
