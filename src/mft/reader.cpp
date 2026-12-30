#include "mft/reader.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>

namespace maior::mft {
namespace {

constexpr std::size_t kAlign = 4096;

struct AlignedFree {
  void operator()(std::byte* data) const { ::operator delete(data, std::align_val_t{kAlign}); }
};
using AlignedBuffer = std::unique_ptr<std::byte, AlignedFree>;

AlignedBuffer aligned_buffer(std::size_t size) {
  return AlignedBuffer(static_cast<std::byte*>(::operator new(size, std::align_val_t{kAlign})));
}

std::size_t round_up(std::size_t value, std::size_t step) {
  return (value + step - 1) / step * step;
}

// The volume offset of an MFT offset, and the bytes that follow it in the same run.
struct Place {
  std::uint64_t volume_offset = 0;
  std::uint64_t contiguous = 0;
};

std::optional<Place> place_of(const std::vector<Extent>& extents, std::uint64_t cluster_size,
                              std::uint64_t offset) {
  const std::uint64_t vcn = offset / cluster_size;
  for (const Extent& extent : extents) {
    if (vcn >= extent.vcn && vcn < extent.vcn + extent.clusters) {
      const std::uint64_t inside = offset - extent.vcn * cluster_size;
      return Place{.volume_offset = extent.lcn * cluster_size + inside,
                   .contiguous = extent.clusters * cluster_size - inside};
    }
  }
  return std::nullopt;
}

bool add_runs(std::vector<Extent>& extents, const DataRuns& runs, std::uint64_t total) {
  std::uint64_t vcn = extents.empty() ? 0 : extents.back().vcn + extents.back().clusters;
  if (runs.start_vcn != vcn || runs.runs.empty()) return false;
  for (const Run& run : runs.runs) {
    if (run.sparse() || !run.clusters || run.clusters > total || vcn > total - run.clusters ||
        static_cast<std::uint64_t>(run.lcn) > total - run.clusters || extents.size() >= 65536)
      return false;
    extents.push_back(
        {.vcn = vcn, .lcn = static_cast<std::uint64_t>(run.lcn), .clusters = run.clusters});
    vcn += run.clusters;
  }
  return runs.last_vcn == vcn - 1;
}

bool disjoint(std::vector<Extent> spans, const std::vector<Extent>& other) {
  spans.insert(spans.end(), other.begin(), other.end());
  std::ranges::sort(spans, {}, &Extent::lcn);
  std::uint64_t end = 0;
  for (const auto& span : spans) {
    if (span.lcn < end) return false;
    end = span.lcn + span.clusters;
  }
  return true;
}

// The buffer address is page aligned. The byte range only needs to cover
// the containing sectors and must remain inside already verified extents.
bool read_mft_record(const Geometry& geometry, const std::vector<Extent>& extents,
                     const ReadVolume& read, std::uint64_t record, std::span<std::byte> out) {
  const std::uint64_t offset = record * geometry.record_size;
  const auto sector = geometry.sector_size;
  const auto start = offset / sector * sector;
  const auto prefix = static_cast<std::size_t>(offset - start);
  const auto size = round_up(prefix + geometry.record_size, sector);
  AlignedBuffer buffer = aligned_buffer(size);
  const auto filled = volume_chunks(geometry, extents, read)(start, std::span(buffer.get(), size));
  if (!filled || *filled != size) return false;
  std::memcpy(out.data(), buffer.get() + prefix, geometry.record_size);
  return true;
}

std::expected<void, Layout> external_list(const Geometry& geometry, const ReadVolume& read,
                                          const DataRuns& runs, const std::vector<Extent>& table,
                                          std::vector<Extent>& storage,
                                          std::vector<ListEntry>& list) {
  constexpr std::size_t kMaxList = 1024 * 1024;
  if (!runs.data_size || runs.data_size > kMaxList || runs.initialized < runs.data_size ||
      runs.initialized > runs.allocated)
    return std::unexpected(Layout::list_size);
  if (!add_runs(storage, runs, geometry.total_clusters) ||
      (runs.last_vcn + 1) * geometry.cluster_size != runs.allocated)
    return std::unexpected(Layout::list_runs);
  if (!disjoint(storage, table)) return std::unexpected(Layout::overlap);
  const auto size = static_cast<std::size_t>(runs.data_size);
  const auto padded = round_up(size, geometry.sector_size);
  auto bytes = aligned_buffer(padded);
  const auto filled = volume_chunks(geometry, storage, read)(0, std::span(bytes.get(), padded));
  if (!filled || *filled != padded) return std::unexpected(Layout::list_read);
  if (!decode_attribute_list(std::span(bytes.get(), size), list))
    return std::unexpected(Layout::list_value);
  return {};
}

}  // namespace

std::expected<MftLocation, Layout> locate_mft(const Geometry& geometry, const ReadVolume& read) {
  if (!std::has_single_bit(geometry.sector_size) || geometry.sector_size < 512 ||
      geometry.sector_size > 4096 || !std::has_single_bit(geometry.cluster_size) ||
      geometry.cluster_size < geometry.sector_size || geometry.cluster_size > 2 * 1024 * 1024 ||
      !std::has_single_bit(geometry.record_size) || geometry.record_size < kFixupBlock ||
      geometry.record_size > 4096 || geometry.total_clusters == 0 ||
      geometry.mft_start_lcn >= geometry.total_clusters ||
      geometry.total_clusters >
          static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) /
              geometry.cluster_size ||
      !geometry.valid_length || geometry.valid_length % geometry.record_size != 0)
    return std::unexpected(Layout::geometry);
  if (geometry.valid_length / geometry.record_size > kMaxRecords)
    return std::unexpected(Layout::record_limit);

  std::vector<std::byte> record(geometry.record_size);
  const auto first_clusters =
      (geometry.record_size + geometry.cluster_size - 1) / geometry.cluster_size;
  if (first_clusters > geometry.total_clusters - geometry.mft_start_lcn)
    return std::unexpected(Layout::geometry);
  const std::vector<Extent> first{
      {.vcn = 0, .lcn = geometry.mft_start_lcn, .clusters = first_clusters}};
  if (!read_mft_record(geometry, first, read, 0, record))
    return std::unexpected(Layout::first_read);
  if (apply_fixup(record) != FixupResult::ok) return std::unexpected(Layout::first_fixup);

  RecordFacts facts;
  ParseOutput names;
  DataRuns runs, list_runs;
  std::vector<ListEntry> list;
  if (parse_record(record, 0, facts, names, &runs, &list, &list_runs) != RecordStatus::ok ||
      facts.base_reference || facts.directory)
    return std::unexpected(Layout::first_attributes);
  if (!facts.has_data || runs.runs.empty() || geometry.valid_length > runs.data_size ||
      geometry.valid_length > runs.initialized || runs.data_size > runs.allocated ||
      runs.initialized > runs.allocated)
    return std::unexpected(Layout::first_data);

  MftLocation location{.data_size = runs.data_size,
                       .attribute_list = facts.has_attribute_list,
                       .nonresident_list = !list_runs.runs.empty()};
  if (runs.runs.front().lcn != static_cast<std::int64_t>(geometry.mft_start_lcn) ||
      !add_runs(location.extents, runs, geometry.total_clusters))
    return std::unexpected(Layout::first_run);
  std::vector<Extent> list_storage;
  if (location.nonresident_list) {
    const auto loaded =
        external_list(geometry, read, list_runs, location.extents, list_storage, list);
    if (!loaded) return std::unexpected(loaded.error());
  }
  if (location.attribute_list) {
    const auto base = static_cast<std::uint64_t>(facts.sequence) << 48;
    std::erase_if(list, [](const ListEntry& entry) {
      return entry.type != AttributeType::data || entry.named;
    });
    std::ranges::sort(list, {}, &ListEntry::start_vcn);
    if (!base || list.empty() || list.front().record != base || list.front().start_vcn)
      return std::unexpected(Layout::list_base);

    for (std::size_t i = 1; i < list.size(); ++i) {
      const auto& part = list[i];
      const auto number = record_of(part.record);
      if (!number || number >= geometry.valid_length / geometry.record_size)
        return std::unexpected(Layout::extent_number);
      if (!read_mft_record(geometry, location.extents, read, number, record))
        return std::unexpected(Layout::extent_read);
      if (apply_fixup(record) != FixupResult::ok) return std::unexpected(Layout::extent_fixup);
      names.names.clear();
      names.pool.clear();
      DataRuns more;
      if (parse_record(record, number, facts, names, &more) != RecordStatus::ok ||
          facts.directory || more.runs.empty())
        return std::unexpected(Layout::extent_attributes);
      if (!facts.sequence || facts.base_reference != base ||
          facts.sequence != sequence_of(part.record))
        return std::unexpected(Layout::extent_identity);
      if (more.start_vcn != part.start_vcn ||
          !add_runs(location.extents, more, geometry.total_clusters))
        return std::unexpected(Layout::extent_runs);
    }
  }
  const auto& last = location.extents.back();
  if ((last.vcn + last.clusters) * geometry.cluster_size < geometry.valid_length)
    return std::unexpected(Layout::coverage);
  if (!disjoint(location.extents, list_storage)) return std::unexpected(Layout::overlap);
  return location;
}

FillChunk volume_chunks(const Geometry& geometry, std::vector<Extent> extents, ReadVolume read) {
  return [geometry, extents = std::move(extents), read = std::move(read)](
             std::uint64_t offset,
             std::span<std::byte> buffer) -> std::expected<std::size_t, std::string> {
    std::size_t filled = 0;
    while (filled < buffer.size()) {
      const auto place = place_of(extents, geometry.cluster_size, offset + filled);
      if (!place) break;
      const auto size = static_cast<std::size_t>(
          std::min<std::uint64_t>(place->contiguous, buffer.size() - filled));
      // A fragmented extent may begin in the middle of an aligned buffer.
      const auto target = buffer.subspan(filled, size);
      AlignedBuffer bounce;
      if (reinterpret_cast<std::uintptr_t>(target.data()) % kAlign) bounce = aligned_buffer(size);
      auto destination = bounce ? std::span(bounce.get(), size) : target;
      if (auto done = read(place->volume_offset, destination); !done)
        return std::unexpected(done.error());
      if (bounce) std::memcpy(target.data(), bounce.get(), size);
      filled += size;
    }
    return filled;
  };
}

}  // namespace maior::mft
