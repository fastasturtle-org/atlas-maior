#include "scan/attr_buffer.h"

#include <sys/stat.h>
#include <sys/vnode.h>

#include <cstring>
#include <type_traits>

namespace maior::os {
namespace {

template <class T>
std::optional<T> read_at(std::span<const std::byte> bytes, std::size_t pos) {
  static_assert(std::is_trivially_copyable_v<T>);
  if (pos > bytes.size() || bytes.size() - pos < sizeof(T)) return std::nullopt;
  T value;
  std::memcpy(&value, bytes.data() + pos, sizeof(T));
  return value;
}

class Reader {
 public:
  Reader(std::span<const std::byte> bytes, std::size_t pos) : bytes_(bytes), pos_(pos) {}

  template <class T>
  [[nodiscard]] bool take(std::optional<T>& out) {
    out = read_at<T>(bytes_, pos_);
    if (out) pos_ += sizeof(T);
    return out.has_value();
  }

  [[nodiscard]] std::size_t pos() const { return pos_; }

 private:
  std::span<const std::byte> bytes_;
  std::size_t pos_;
};

UnixTime time_of(const std::optional<timespec>& time) {
  return time ? to_unix_time(time->tv_sec) : kNoTime;
}

Kind kind_of(std::uint32_t object_type) {
  switch (object_type) {
    case VREG:
      return Kind::file;
    case VDIR:
      return Kind::dir;
    case VLNK:
      return Kind::symlink;
    default:
      return Kind::other;
  }
}

}  // namespace

std::optional<std::uint32_t> read_u32(std::span<const std::byte> bytes, std::size_t pos) {
  return read_at<std::uint32_t>(bytes, pos);
}

// Entry layout: u32 length, an attribute_set_t of what was returned, then the values in bit
// order (common, dir, file, extended), only for returned bits. ATTR_CMN_ERROR, if asked for, comes
// first.
std::optional<RawEntry> parse_entry(std::span<const std::byte> entry) {
  const auto returned = read_at<attribute_set_t>(entry, sizeof(std::uint32_t));
  if (!returned) return std::nullopt;
  const std::uint32_t common = returned->commonattr;
  const std::uint32_t dir = returned->dirattr;
  const std::uint32_t file = returned->fileattr;
  Reader reader(entry, sizeof(std::uint32_t) + sizeof(attribute_set_t));
  RawEntry raw;

  if (common & ATTR_CMN_ERROR) {
    std::optional<std::uint32_t> error;
    if (!reader.take(error)) return std::nullopt;
    if (*error != 0) raw.error = error;
  }
  if (common & ATTR_CMN_NAME) {
    const std::size_t field = reader.pos();
    std::optional<attrreference_t> ref;
    if (!reader.take(ref)) return std::nullopt;
    // attr_dataoffset counts from the attrreference_t, not the entry; attr_length includes the NUL.
    const auto start = static_cast<std::int64_t>(field) + ref->attr_dataoffset;
    if (start < 0) return std::nullopt;
    const auto begin = static_cast<std::size_t>(start);
    const std::size_t length = ref->attr_length;
    if (begin > entry.size() || entry.size() - begin < length) return std::nullopt;
    const auto* chars = reinterpret_cast<const char*>(entry.data() + begin);
    if (length > 0 && chars[length - 1] == '\0') raw.name = std::string_view(chars, length - 1);
  }
  if ((common & ATTR_CMN_DEVID) && !reader.take(raw.dev)) return std::nullopt;
  if ((common & ATTR_CMN_OBJTYPE) && !reader.take(raw.object_type)) return std::nullopt;
  if ((common & ATTR_CMN_CRTIME) && !reader.take(raw.created)) return std::nullopt;
  if ((common & ATTR_CMN_MODTIME) && !reader.take(raw.modified)) return std::nullopt;
  if ((common & ATTR_CMN_FILEID) && !reader.take(raw.file_id)) return std::nullopt;
  if ((dir & ATTR_DIR_MOUNTSTATUS) && !reader.take(raw.mount_status)) return std::nullopt;
  if ((dir & ATTR_DIR_ALLOCSIZE) && !reader.take(raw.dir_allocated)) return std::nullopt;
  if ((file & ATTR_FILE_LINKCOUNT) && !reader.take(raw.link_count)) return std::nullopt;
  if ((file & ATTR_FILE_ALLOCSIZE) && !reader.take(raw.file_allocated)) return std::nullopt;
  if ((file & ATTR_FILE_DATALENGTH) && !reader.take(raw.data_length)) return std::nullopt;
  if ((file & ATTR_FILE_DATAALLOCSIZE) && !reader.take(raw.data_allocated)) return std::nullopt;
  const auto ext = returned->forkattr;
  if ((ext & ATTR_CMNEXT_REALDEVID) && !reader.take(raw.real_dev)) return std::nullopt;
  if ((ext & ATTR_CMNEXT_CLONEID) && !reader.take(raw.clone_id)) return std::nullopt;
  if ((ext & ATTR_CMNEXT_EXT_FLAGS) && !reader.take(raw.ext_flags)) return std::nullopt;
  if ((ext & ATTR_CMNEXT_CLONE_REFCNT) && !reader.take(raw.clone_refs)) return std::nullopt;
  return raw;
}

std::optional<Entry> complete_entry(const RawEntry& raw) {
  if (!raw.name || !raw.dev || !raw.object_type || !raw.file_id) return std::nullopt;
  Entry entry{
      .name = *raw.name,
      .kind = kind_of(*raw.object_type),
      .dev = *raw.dev,
      .file_id = *raw.file_id,
      .created = time_of(raw.created),
      .modified = time_of(raw.modified),
  };
  if (entry.kind == Kind::dir) {
    if (!raw.mount_status || !raw.dir_allocated) return std::nullopt;
    entry.allocated = *raw.dir_allocated;
    entry.mount_point = (*raw.mount_status & DIR_MNTSTATUS_MNTPOINT) != 0;
    return entry;
  }
  if (!raw.link_count || !raw.file_allocated || !raw.data_length) return std::nullopt;
  entry.link_count = *raw.link_count;
  entry.allocated = *raw.file_allocated;
  entry.logical = *raw.data_length;
  // A modified clone can still share some blocks. Only a full clone has a
  // provable common size. The stream id does not cover the resource fork.
  if (entry.kind == Kind::file && (raw.ext_flags.value_or(0) & EF_SHARES_ALL_BLOCKS) &&
      raw.real_dev && raw.clone_id.value_or(0) && raw.clone_refs.value_or(0) > 1 &&
      raw.data_allocated.value_or(0) && *raw.data_allocated <= entry.allocated) {
    entry.clone = {*raw.clone_id, *raw.data_allocated, *raw.real_dev, *raw.clone_refs};
  }
  return entry;
}

}  // namespace maior::os
