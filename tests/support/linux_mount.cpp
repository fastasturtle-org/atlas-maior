#include "support/linux_mount.h"

#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <map>
#include <mutex>
#include <system_error>

namespace maior::test {
namespace {

using Kind = LinuxMount::Kind;
std::mutex mutex;
std::map<std::pair<std::uint64_t, std::uint64_t>, Kind> mounts;

}  // namespace

LinuxMount::LinuxMount(const std::filesystem::path& path, Kind kind) {
  struct stat st{};
  if (::lstat(path.c_str(), &st) != 0) throw std::system_error(errno, std::generic_category());
  dev_ = st.st_dev;
  ino_ = st.st_ino;
  const std::lock_guard lock(mutex);
  mounts[{dev_, ino_}] = kind;
}

LinuxMount::~LinuxMount() {
  const std::lock_guard lock(mutex);
  mounts.erase({dev_, ino_});
}

extern "C" int __real_statx(int, const char*, int, unsigned, struct statx*);

extern "C" int __wrap_statx(int fd, const char* name, int flags, unsigned mask, struct statx* st) {
  const int result = __real_statx(fd, name, flags, mask, st);
  if (result != 0) return result;
  const std::lock_guard lock(mutex);
  const auto found = mounts.find({makedev(st->stx_dev_major, st->stx_dev_minor), st->stx_ino});
  if (found == mounts.end()) return 0;
  switch (found->second) {
    case Kind::bind:
      st->stx_attributes_mask |= STATX_ATTR_MOUNT_ROOT;
      st->stx_attributes |= STATX_ATTR_MOUNT_ROOT;
      break;
    case Kind::other_device:
      st->stx_dev_minor ^= 1;
      break;
    case Kind::same_id:
    case Kind::other_id:
    case Kind::unknown:
      st->stx_attributes_mask &= ~STATX_ATTR_MOUNT_ROOT;
      if (found->second == Kind::other_id) ++st->stx_mnt_id;
      if (found->second == Kind::unknown) st->stx_mask &= ~STATX_MNT_ID;
      break;
  }
  return 0;
}

}  // namespace maior::test
