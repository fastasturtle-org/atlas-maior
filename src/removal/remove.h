#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "removal/target.h"
#include "scan/entry.h"
#include "util/function_ref.h"

namespace maior::removal {

inline constexpr std::size_t kMaxMessages = 20;

// Read from any thread while the removal runs.
struct RemoveCounters {
  std::atomic<std::uint64_t> files{0};  // everything but directories
  std::atomic<std::uint64_t> bytes{0};  // a file with more links frees nothing yet
};

struct RemoveReport {
  std::uint64_t errors = 0;
  std::uint64_t denied = 0;           // of the errors: permission denied
  std::uint64_t locked = 0;           // of the errors: a lock flag on the entry or its folder
  std::vector<std::string> messages;  // the first kMaxMessages
  bool stopped = false;
};

// "permission denied: N, locked: M" with the causes that occurred; empty without them.
[[nodiscard]] std::string causes(const RemoveReport& report);

// Names below a target that the removal leaves. A kept node is not touched; a node that is not
// kept is a folder on the way to kept items: it is entered and stays, with only its other entries
// removed.
struct KeepTree {
  bool kept = false;
  std::map<std::string, KeepTree, std::less<>> children;

  // Names from a child of the target down to the kept item. Inside a kept item it does nothing;
  // above kept items it takes their place.
  void add(std::span<const std::string> names);
  [[nodiscard]] const KeepTree* find(std::string_view name) const;
};

// The removal enters a directory only on the device of its parent and never a mount point.
[[nodiscard]] bool may_enter(std::int32_t parent_dev, const os::Entry& child,
                             std::uint64_t parent_mount = 0);

// Removes the item and, for a directory, everything in it, with directory descriptors only. A
// link is removed, never followed. After an error it goes on with the rest and leaves the
// parents of the failed item. When a removal in a directory inside the item fails for lack of
// permission and the directory is the user's, it gets the owner's write and search bits through
// its descriptor, and the removal is tried once more; the directory gets its mode back before it
// is left. on_top gets each direct child of a directory target before its removal. With keep, the
// kept items and the folders on the way to them stay, the target too.
[[nodiscard]] RemoveReport remove_target(const Target& target, RemoveCounters& counters,
                                         FunctionRef<void(std::string_view)> on_top,
                                         std::stop_token stop, const KeepTree* keep = nullptr);

}  // namespace maior::removal
