#pragma once

#include <sys/attr.h>
#include <time.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "scan/entry.h"

namespace maior::os {

struct AttrRequest {
  std::uint32_t common = 0;
  std::uint32_t dir = 0;
  std::uint32_t file = 0;
  std::uint32_t extended = 0;
};

inline constexpr AttrRequest kFullRequest{
    .common = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME | ATTR_CMN_DEVID | ATTR_CMN_OBJTYPE |
              ATTR_CMN_CRTIME | ATTR_CMN_MODTIME | ATTR_CMN_FILEID | ATTR_CMN_ERROR,
    .dir = ATTR_DIR_MOUNTSTATUS | ATTR_DIR_ALLOCSIZE,
    .file =
        ATTR_FILE_LINKCOUNT | ATTR_FILE_ALLOCSIZE | ATTR_FILE_DATALENGTH | ATTR_FILE_DATAALLOCSIZE,
    .extended = ATTR_CMNEXT_REALDEVID | ATTR_CMNEXT_CLONEID | ATTR_CMNEXT_EXT_FLAGS |
                ATTR_CMNEXT_CLONE_REFCNT,
};

// One getattrlistbulk entry. A field is nullopt when the kernel left that attribute out.
struct RawEntry {
  std::optional<std::uint32_t> error;
  std::optional<std::string_view> name;  // followed by a NUL byte in the buffer
  std::optional<std::int32_t> dev;
  std::optional<std::uint32_t> object_type;
  std::optional<timespec> created;
  std::optional<timespec> modified;
  std::optional<std::uint64_t> file_id;
  std::optional<std::uint32_t> mount_status;
  std::optional<std::uint64_t> dir_allocated;
  std::optional<std::uint32_t> link_count;
  std::optional<std::uint64_t> file_allocated;
  std::optional<std::uint64_t> data_length;
  std::optional<std::uint64_t> data_allocated;
  std::optional<std::int32_t> real_dev;
  std::optional<std::uint64_t> clone_id;
  std::optional<std::uint64_t> ext_flags;
  std::optional<std::uint32_t> clone_refs;
};

[[nodiscard]] std::optional<std::uint32_t> read_u32(std::span<const std::byte> bytes,
                                                    std::size_t pos);

// nullopt if an attribute runs past the entry (corrupt or truncated buffer).
[[nodiscard]] std::optional<RawEntry> parse_entry(std::span<const std::byte> entry);

[[nodiscard]] std::optional<Entry> complete_entry(const RawEntry& raw);

}  // namespace maior::os
