#include "mft/catalog.h"

#include <algorithm>
#include <cstring>
#include <memory>

#include "scan/windows_util.h"

namespace maior::mft {
namespace {

UnixTime time_of(std::int64_t ticks) { return ticks > 0 ? os::win::unix_time(ticks) : kNoTime; }

constexpr std::size_t kChunk = 4 * 1024 * 1024;
constexpr std::size_t kMaxChildren = 1u << 20;

using R = ListingReason;

// Only the checks from loading the table and comparing it with USN need
// space on every volume record. Later checks use the full mask on the stack.
static_assert(listing_bit(R::name_changed) <= UINT16_MAX);
constexpr std::uint16_t early(R reason) { return static_cast<std::uint16_t>(listing_bit(reason)); }

std::uint16_t child_reasons(const RecordFacts& record, const ParseOutput& names) {
  std::uint16_t reasons = 0;
  if (record.has_attribute_list) reasons |= early(R::child_attribute_list);
  if (record.number != record.base) reasons |= early(R::child_extension);
  if (record.has_reparse) reasons |= early(R::child_reparse);
  if (names.names.size() > 1) {
    reasons |= early(R::multiple_names);
  } else if (record.link_count > 1) {
    const bool alias = record.link_count == 2 && record.dos_names == 1 && names.names.size() == 1 &&
                       names.names.front().space == NameSpace::win32 &&
                       names.names.front().parent == record.dos_parent;
    reasons |= early(alias ? R::dos_alias : R::other_link_count);
  }
  if ((!record.directory && !record.has_data) || !record.sequence || !record.modified)
    reasons |= early(R::incomplete_child);
  return reasons;
}

}  // namespace

bool Catalog::load(const Geometry& geometry, const ReadVolume& source,
                   FunctionRef<bool()> cancelled) {
  if (cancelled()) return false;
  const auto location = locate_mft(geometry, source);
  if (!location) {
    layout_ = location.error();
    return reject(ReaderExit::table_layout);
  }
  layout_ = location->nonresident_list ? Layout::external
            : location->attribute_list ? Layout::resident
                                       : Layout::simple;
  const auto count = static_cast<std::size_t>(geometry.valid_length / geometry.record_size);
  if (count <= kFirstUserRecord || !folders_.empty()) return reject(ReaderExit::table_layout);
  folders_.resize(count);
  rows_.reserve(count);
  const auto fill = volume_chunks(geometry, location->extents, source);
  struct alignas(4096) Chunk {
    std::byte bytes[kChunk];
  };
  const auto chunk = std::make_unique_for_overwrite<Chunk>();
  ParseOutput names;
  for (std::uint64_t offset = 0; offset < geometry.valid_length; offset += kChunk) {
    if (cancelled()) return false;
    const auto size =
        static_cast<std::size_t>(std::min<std::uint64_t>(geometry.valid_length - offset, kChunk));
    const auto bytes =
        (size + geometry.sector_size - 1) / geometry.sector_size * geometry.sector_size;
    const auto done = fill(offset, std::span(chunk->bytes).first(bytes));
    if (!done) return reject(ReaderExit::table_read);
    if (*done < bytes) return reject(ReaderExit::table_short_read);
    for (std::size_t at = 0; at < size; at += geometry.record_size) {
      auto bytes_of = std::span(chunk->bytes).subspan(at, geometry.record_size);
      const auto number = (offset + at) / geometry.record_size;
      if (number < kFirstUserRecord && number != kRootRecord) continue;
      names.pool.clear();
      names.names.clear();
      RecordFacts record;
      const auto status = read_record(bytes_of, number, record, names);
      if (status == RecordStatus::free) continue;
      if (status == RecordStatus::not_a_record &&
          std::ranges::all_of(bytes_of, [](std::byte b) { return b == std::byte{}; }))
        continue;
      if (status == RecordStatus::not_a_record) return reject(ReaderExit::table_header);
      if (status == RecordStatus::torn) return reject(ReaderExit::table_torn);
      if (status != RecordStatus::ok) return reject(ReaderExit::table_attributes);
      if (!add(record, names)) return false;
    }
  }
  return !cancelled();
}

bool Catalog::add(const RecordFacts& record, const ParseOutput& names) {
  const bool extension = record.number != record.base;
  if (record.directory && !extension) {
    auto& folder = folders_[record.number];
    folder.sequence = record.sequence;
    folder.modified = time_of(record.modified);
    if (record.has_reparse) folder.reasons |= early(R::dir_reparse);
    if (record.has_attribute_list) folder.reasons |= early(R::dir_attribute_list);
  }
  if (record.number == kRootRecord) return record.directory || reject(ReaderExit::table_root);
  const auto reasons = child_reasons(record, names);
  for (const NameRef& name : names.names) {
    const auto parent = record_of(name.parent);
    if (parent >= folders_.size()) return reject(ReaderExit::table_parent);
    auto& owner = folders_[parent];
    // Allow Windows to settle metadata for reparse points, split records and
    // alternate names. Two hard links can have different cached directory metadata.
    // Never follow a junction, even if its record says directory.
    if (reasons) {
      owner.reasons |= reasons;
      folders_[record.number].row =
          kOmitted | (static_cast<std::uint32_t>(reasons) << 16) | record.sequence;
      continue;
    }
    if (rows_.size() >= kMaxEntries) return reject(ReaderExit::table_entries_limit);
    if (names_.size() + name.length > kMaxNames / sizeof(char16_t))
      return reject(ReaderExit::table_names_limit);
    auto id = record.number | (static_cast<std::uint64_t>(record.sequence) << 48);
    folders_[record.number].row = static_cast<std::uint32_t>(rows_.size());
    rows_.push_back({.id = id,
                     .parent = name.parent,
                     .usn = record.usn,
                     .logical = record.directory ? 0 : record.logical,
                     .allocated = record.directory ? 0 : record.allocated,
                     .created = time_of(record.created),
                     .modified = time_of(record.modified),
                     .next = owner.first,
                     .offset = static_cast<std::uint32_t>(names_.size()),
                     .length = name.length,
                     .dir = record.directory});
    owner.first = static_cast<std::uint32_t>(rows_.size() - 1);
    names_.append(names.pool.data() + name.offset, name.length);
  }
  return true;
}

void Catalog::observe(std::uint64_t id, std::uint64_t parent, std::int64_t usn,
                      std::u16string_view name, bool directory, bool reparse) {
  const auto number = record_of(id);
  const auto parent_number = record_of(parent);
  if (number < kFirstUserRecord || parent_number >= folders_.size()) return;
  auto& containing = folders_[parent_number];
  if (!containing.sequence || containing.sequence != sequence_of(parent)) return;
  if (reparse) {
    containing.reasons |= early(R::child_reparse);
    return;
  }
  const auto index = number < folders_.size() ? folders_[number].row : kEnd;
  if (index & kOmitted) {
    // The same record still has the same rejection, even in a new parent.
    // Repeating that reason is idempotent. A reused slot is a missing row.
    if (index == kEnd || static_cast<std::uint16_t>(index) != sequence_of(id))
      containing.reasons |= early(R::missing_row);
    else
      containing.reasons |= static_cast<std::uint16_t>((index & ~kOmitted) >> 16);
    return;
  }
  auto& row = rows_[index];
  std::uint16_t reasons = 0;
  if (usn <= 0)
    reasons |= early(R::usn_missing);
  else if (usn != row.usn)
    reasons |= early(R::usn_changed);
  if (row.id != id) reasons |= early(R::id_changed);
  if (row.parent != parent) reasons |= early(R::parent_changed);
  if (row.dir != directory) reasons |= early(R::type_changed);
  if (std::u16string_view(names_.data() + row.offset, row.length) != name)
    reasons |= early(R::name_changed);
  if (reasons)
    containing.reasons |= reasons;
  else
    row.current = true;
}

bool Catalog::children(const os::DirInfo& parent, std::vector<Child>& out,
                       ListingMask* reasons) const {
  if (reasons) *reasons = 0;
  const auto list = [reasons](ListingMask mask) {
    if (reasons) *reasons = mask;
    return false;
  };
  const auto number = record_of(parent.file_id);
  if (number >= folders_.size()) return list(listing_bit(R::folder_identity));
  const Folder& folder = folders_[number];
  if (!folder.sequence || folder.sequence != sequence_of(parent.file_id))
    return list(listing_bit(R::folder_identity));
  ListingMask flags = folder.reasons;
  if (folder.modified == kNoTime || parent.modified != folder.modified)
    flags |= listing_bit(R::folder_modified);
  if (flags) return list(flags);
  for (auto index = folder.first; index != kEnd; index = rows_[index].next) {
    const Row& row = rows_[index];
    if (!row.current) flags |= listing_bit(R::unconfirmed_row);
    if (row.parent != parent.file_id) flags |= listing_bit(R::row_parent);
    if (out.size() >= kMaxChildren) flags |= listing_bit(R::row_limit);
    if (flags) return list(flags);
    std::wstring wide(row.length, L'\0');
    std::memcpy(wide.data(), names_.data() + row.offset, row.length * sizeof(char16_t));
    auto name = os::win::to_utf8(wide);
    if (!component(name) || os::win::to_wide(name) != wide)
      return list(listing_bit(R::invalid_name));
    out.push_back({.frame = {.id = row.id,
                             .allocated = row.allocated,
                             .logical = row.logical,
                             .created = row.created,
                             .modified = row.modified,
                             .type = row.dir ? Type::folder : Type::file},
                   .name = std::move(name)});
  }
  return true;
}

}  // namespace maior::mft
