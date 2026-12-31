#pragma once

#include <cstdint>
#include <filesystem>

namespace maior::test {

// Override only the statx mount metadata of a temporary inode, including queries on its open fd.
// The real directory, its contents and their identities stay in place.
class LinuxMount {
 public:
  enum class Kind { bind, other_device, same_id, other_id, unknown };

  explicit LinuxMount(const std::filesystem::path& path, Kind kind = Kind::bind);
  ~LinuxMount();
  LinuxMount(const LinuxMount&) = delete;
  LinuxMount& operator=(const LinuxMount&) = delete;

 private:
  std::uint64_t dev_;
  std::uint64_t ino_;
};

}  // namespace maior::test
