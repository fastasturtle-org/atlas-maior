#include "server/quick_pass.h"

#include <optional>
#include <utility>
#include <vector>

#include "scan/os.h"
#include "scan/walk.h"
#include "util/function_ref.h"

namespace maior::server {
namespace {

using Clock = std::chrono::steady_clock;

struct Pass {
  Clock::time_point deadline;
  std::stop_token stop;
  std::int32_t dev = 0;  // of the root: as the walk, the pass does not enter another volume
  // read_entries, not read_names: the walk lists the same way, and readdir sets errno, which
  // ThreadSanitizer on macOS takes for a race once this thread ends and another reuses its slot.
  os::EntryBuffer buffer{os::EntryBuffer::kDefaultSize};

  [[nodiscard]] bool over() const { return stop.stop_requested() || Clock::now() >= deadline; }

  // The entries the walk counts: not a folder that it does not enter.
  void list(const os::Dir& dir, FunctionRef<void(const os::Entry&)> visit) {
    (void)dir.read_entries(buffer, [&](const std::expected<os::Entry, os::EntryError>& entry) {
      if (!entry) return;
      if (entry->kind == os::Kind::dir && !same_volume(*entry, dev)) return;
      visit(*entry);
    });
  }
};

}  // namespace

QuickCounts quick_pass(const std::filesystem::path& root, std::chrono::milliseconds budget,
                       std::stop_token stop) {
  // This preview runs outside the walk's thread pool.
  os::stop_dataless_downloads_of_thread();
  Pass pass{.deadline = Clock::now() + budget, .stop = std::move(stop)};
  QuickCounts counts;
  const auto dir = os::Dir::open(root);
  if (!dir) return counts;
  const auto info = dir->info();
  if (!info) return counts;
  pass.dev = info->dev;
  pass.list(*dir, [&](const os::Entry& entry) {
    counts.names.emplace_back(entry.name);
    counts.top.emplace(entry.name, 0);
    if (entry.kind == os::Kind::dir) counts.children.try_emplace(std::string(entry.name));
  });
  // Each folder is opened from the one above it, never by path: no link is followed.
  std::vector<std::pair<std::string, std::string>> second;
  for (const std::string& name : counts.names) {
    const auto folder = counts.children.find(name);
    if (folder == counts.children.end()) continue;
    if (pass.over()) return counts;
    const auto top = dir->open_at(name.c_str());
    if (!top) continue;
    pass.list(*top, [&](const os::Entry& entry) {
      ++counts.top[name];
      if (entry.kind != os::Kind::dir) return;
      folder->second.emplace(entry.name, 0);
      second.emplace_back(name, entry.name);
    });
  }
  for (std::size_t i = 0; i < second.size();) {
    const std::string& name = second[i].first;
    const auto top = dir->open_at(name.c_str());
    for (; i < second.size() && second[i].first == name; ++i) {
      if (pass.over()) return counts;
      if (!top) continue;
      const std::string& child = second[i].second;
      const auto folder = top->open_at(child.c_str());
      if (!folder) continue;
      std::uint64_t own = 0;
      pass.list(*folder, [&](const os::Entry&) { ++own; });
      counts.children[name][child] = own;
      counts.top[name] += own;
    }
  }
  return counts;
}

}  // namespace maior::server
