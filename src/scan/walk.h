#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "scan/entry.h"

namespace maior {

// getattrlistbulk reports a mount point with the parent volume's dev, so only the mount status
// catches it. The dev check is for the lstat fallback, which does see the mounted root.
[[nodiscard]] inline bool same_volume(const os::Entry& entry, std::int32_t root_dev) {
  return !entry.mount_point && entry.dev == root_dev;
}

// One link of a file that has more than one. `chunk` and `record` find its file record in the
// results of `worker` (file mode only).
struct Link {
  std::uint32_t dir = 0;
  std::string name;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  std::size_t worker = 0;
  std::size_t chunk = 0;
  std::size_t record = 0;
  os::Clone clone{};
  std::uint64_t file_id = 0;
};

// The links of each file, keyed by (dev, file id). Only files with link_count > 1 get here, so
// the sharded locks stay off the hot path.
class LinkSet {
 public:
  void add(std::int32_t dev, std::uint64_t file_id, Link link);
  // One group per file, with the links in the order they came.
  [[nodiscard]] std::vector<std::vector<Link>> take();

 private:
  struct Key {
    std::int32_t dev;
    std::uint64_t file_id;
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    std::size_t operator()(const Key& key) const noexcept;
  };
  struct Shard {
    std::mutex mutex;
    std::unordered_map<Key, std::vector<Link>, KeyHash> files;
  };

  std::array<Shard, 64> shards_;
};

}  // namespace maior
