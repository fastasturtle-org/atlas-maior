#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "mft/ntfs.h"

namespace maior::mft {

inline constexpr std::size_t kMaxRecords = 16 * 1024 * 1024;
inline constexpr std::size_t kMaxNames = 512 * 1024 * 1024;

struct Geometry {
  std::uint32_t record_size = 1024;
  std::uint32_t cluster_size = 4096;
  std::uint32_t sector_size = 512;
  std::uint64_t valid_length = 0;  // bytes of the MFT in use (MftValidDataLength)
  std::uint64_t serial = 0;
  std::uint64_t total_clusters = 0;
  std::uint64_t mft_start_lcn = 0;
};

// A piece of the MFT on the volume, in clusters.
struct Extent {
  std::uint64_t vcn = 0;
  std::uint64_t lcn = 0;
  std::uint64_t clusters = 0;
};

// Reads bytes at an offset of the volume; offset and size are multiples of the sector size.
using ReadVolume = std::function<std::expected<void, std::string>(std::uint64_t offset,
                                                                  std::span<std::byte> buffer)>;

struct MftLocation {
  std::vector<Extent> extents;
  std::uint64_t data_size = 0;  // of the $DATA of $MFT
  bool attribute_list = false;  // the run list goes on in other records
  bool nonresident_list = false;
};

// Only these categories can leave the helper. They contain no disk addresses.
enum class Layout : std::uint32_t {
  unknown,
  simple,
  resident,
  external,
  geometry,
  record_limit,
  first_read,
  first_fixup,
  first_attributes,
  first_data,
  first_run,
  list_size,
  list_runs,
  list_read,
  list_value,
  list_base,
  extent_number,
  extent_read,
  extent_fixup,
  extent_attributes,
  extent_identity,
  extent_runs,
  overlap,
  coverage
};

// Reads record 0 and follows its run list, and an $ATTRIBUTE_LIST in record 0 if there is one.
[[nodiscard]] std::expected<MftLocation, Layout> locate_mft(const Geometry& geometry,
                                                            const ReadVolume& read);

// Fills a buffer with the MFT bytes from `offset` on; returns the bytes filled.
using FillChunk = std::function<std::expected<std::size_t, std::string>(
    std::uint64_t offset, std::span<std::byte> buffer)>;

// FillChunk for an MFT on a volume, through its extents.
[[nodiscard]] FillChunk volume_chunks(const Geometry& geometry, std::vector<Extent> extents,
                                      ReadVolume read);

}  // namespace maior::mft
