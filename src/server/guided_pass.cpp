#include "server/guided_pass.h"

#include <queue>
#include <unordered_map>
#include <utility>

namespace maior::server {
namespace {

using store::Shape;

std::optional<std::int32_t> device_of(const os::Dir& dir) {
  const auto info = dir.info();
  if (!info) return std::nullopt;
  return info->dev;
}

// The folders from the root down to the block, root excluded, opened one by one. A folder on
// another device than its parent (a file system mounted since the last scan) is not entered.
std::optional<os::Dir> open_block(const os::Dir& root, std::int32_t root_device, const Shape& shape,
                                  const std::vector<std::string>& names, std::uint32_t block) {
  std::vector<std::uint32_t> chain;
  for (auto at = block; at != 0; at = shape.blocks[at].parent) chain.push_back(at);
  std::optional<os::Dir> dir;
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    auto next = (dir ? *dir : root).open_at(names[*it].c_str());
    if (!next || !same_device(root_device, device_of(*next))) return std::nullopt;
    dir = std::move(*next);
  }
  return dir;
}

}  // namespace

bool same_device(std::int32_t parent, std::optional<std::int32_t> child) {
  return child && *child == parent;
}

GuidedNames guided_names(const std::string& root, const Shape& shape, const GuidedBudget& budget,
                         std::stop_token stop) {
  const auto count = shape.blocks.size();
  GuidedNames result{.names = std::vector<std::string>(count)};
  auto& names = result.names;
  if (count == 0) return result;
  const auto deadline = std::chrono::steady_clock::now() + budget.time;
  const auto go_on = [&] {
    return !stop.stop_requested() && std::chrono::steady_clock::now() < deadline;
  };
  std::unordered_map<std::uint64_t, std::uint32_t> by_hash;
  std::vector<bool> worth_listing(count, false);
  for (std::uint32_t i = 1; i < count; ++i) {
    if (shape.blocks[i].hash == 0) continue;
    by_hash.emplace(shape.blocks[i].hash, i);
    worth_listing[shape.blocks[i].parent] = true;
  }
  auto root_dir = os::Dir::open(root);
  if (!root_dir) return result;
  const auto root_device = device_of(*root_dir);
  if (!root_device) return result;
  std::vector<std::string> paths(count);
  std::priority_queue<std::pair<std::uint64_t, std::uint32_t>> queue;
  queue.emplace(shape.blocks[0].size, 0);
  std::size_t& folders = result.folders;
  std::size_t& entries = result.entries;
  while (!queue.empty() && folders < budget.folders && entries < budget.entries && go_on()) {
    const auto block = queue.top().second;
    queue.pop();
    if (!worth_listing[block]) continue;
    const auto dir = block == 0 ? std::optional<os::Dir>()
                                : open_block(*root_dir, *root_device, shape, names, block);
    if (block != 0 && !dir) continue;
    ++folders;
    const std::string& above = paths[block];
    const auto limit = std::min(budget.per_folder, budget.entries - entries);
    (void)(dir ? *dir : *root_dir).read_names(limit, [&](std::string_view name, os::Kind kind) {
      ++entries;
      const std::string path = above.empty() ? std::string(name) : above + "/" + std::string(name);
      const auto found = by_hash.find(store::path_hash(shape.salt, path));
      if (found != by_hash.end()) {
        const auto child = found->second;
        if (shape.blocks[child].parent == block && names[child].empty()) {
          names[child] = name;
          if (shape.blocks[child].dir && kind == os::Kind::dir && worth_listing[child]) {
            paths[child] = path;
            queue.emplace(shape.blocks[child].size, child);
          }
        }
      }
      // The clock costs little next to a name read from the kernel.
      return go_on();
    });
  }
  return result;
}

}  // namespace maior::server
