#include "server/live_folder.h"

#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "query/treemap.h"
#include "tree/builder.h"

namespace maior::server {
namespace {

struct Found {
  std::size_t worker = 0;
  LoggedDir dir;
};

// The subtree below the folder `root` from the folders of the given tracks: parents first.
std::expected<tree::Tree, api::FolderRefusal> subtree(const RecordLog& records,
                                                      std::span<const std::uint32_t> tracks,
                                                      std::uint32_t root) {
  std::vector<Found> found;
  std::uint64_t entries = 0;
  for (const std::uint32_t track : tracks) {
    records.dirs_of(track, [&](std::size_t worker, const LoggedDir& dir) {
      entries += 1 + dir.files;
      if (entries > kMaxFolderEntries) return false;
      found.push_back({worker, dir});
      return true;
    });
    if (entries > kMaxFolderEntries) return std::unexpected(api::FolderRefusal::too_large);
  }
  std::unordered_map<std::uint32_t, std::vector<std::size_t>> below;
  std::optional<std::size_t> top;
  for (std::size_t i = 0; i < found.size(); ++i) {
    if (found[i].dir.id == root) {
      top = i;
    } else {
      below[found[i].dir.parent].push_back(i);
    }
  }
  if (!top) return std::unexpected(api::FolderRefusal::not_read);
  tree::TreeBuilder builder("", found[*top].dir.allocated);
  builder.reserve(entries, 0);
  std::vector<std::pair<std::size_t, tree::NodeRef>> queue{{*top, tree::kRoot}};
  for (std::size_t q = 0; q < queue.size(); ++q) {
    const auto [i, node] = queue[q];
    const bool whole =
        records.files(found[i].worker, found[i].dir,
                      [&, node = node](const FileRecord& file, std::string_view name) {
                        builder.add_file(node, name, file.allocated, file.logical);
                      });
    if (!whole) return std::unexpected(api::FolderRefusal::not_read);
    const auto children = below.find(found[i].dir.id);
    if (children == below.end()) continue;
    for (const std::size_t child : children->second) {
      queue.emplace_back(child, builder.add_dir(node, "", found[child].dir.allocated));
    }
  }
  return std::move(builder).build();
}

std::int64_t wire_id(tree::NodeRef node) {
  return node == tree::kNoNode ? -1 : static_cast<std::int64_t>(node.value());
}

}  // namespace

std::expected<api::FolderMap, api::FolderRefusal> folder_map(const LiveTracker& tracker,
                                                             std::uint32_t track, double width,
                                                             double height) {
  // The fence: every folder below that the walk finished is seen with its records.
  // A parent's finish is read before its listing, so the tracks below it are seen.
  std::vector<std::uint32_t> tracks{track};
  for (std::size_t i = 0; i < tracks.size(); ++i) {
    const std::uint32_t at = tracks[i];
    if (!tracker.sample(at).done()) return std::unexpected(api::FolderRefusal::not_read);
    if (!tracker.split_track(at)) continue;
    for (const ListedEntry& entry : tracker.listing(at).dirs) tracks.push_back(entry.track);
  }
  const RecordLog* log = tracker.log();
  if (log == nullptr) return std::unexpected(api::FolderRefusal::not_read);
  const std::uint32_t root = tracker.dir_of(track);
  std::expected<tree::Tree, api::FolderRefusal> tree =
      std::unexpected(api::FolderRefusal::not_read);
  const bool open =
      log->read([&](const RecordLog& records) { tree = subtree(records, tracks, root); });
  if (!tree) return std::unexpected(tree.error());
  if (!open) return std::unexpected(api::FolderRefusal::not_read);
  const query::TreemapRequest request{
      .width = width, .height = height, .min_px = 3, .max_rects = 4000};
  const query::TreemapResult result = query::treemap(*tree, tree::kRoot, request);
  api::FolderMap map{.width = width, .height = height};
  map.rects.reserve(result.rects.size());
  for (const query::MapRect& rect : result.rects) {
    map.rects.push_back({.id = wire_id(rect.node),
                         .parent = wire_id(rect.parent),
                         .depth = rect.depth,
                         .kind = static_cast<std::uint8_t>(rect.kind),
                         .group = rect.color,
                         .box = rect.box});
  }
  return map;
}

}  // namespace maior::server
