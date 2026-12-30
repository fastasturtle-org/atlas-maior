#include "server/scan_tree.h"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#include "query/node.h"
#include "tree/builder.h"
#include "util/free_storage.h"

namespace maior::server {

using tree::NodeRef;

tree::Tree tree_from_scan(ScanResult scan, std::pmr::memory_resource* memory, UnixTime time_limit) {
  if (!scan.files) throw std::invalid_argument("tree_from_scan needs a file-mode scan");
  std::vector<FileChunk> chunks = std::exchange(*scan.files, {});

  // A directory's own size on disk is its total minus its files.
  std::pmr::vector<std::uint64_t> self(scan.dirs.size(), memory);
  for (std::size_t id = 0; id < scan.dirs.size(); ++id) self[id] = scan.dirs[id].own.allocated;
  std::size_t files = 0;
  std::size_t hard_links = 0;
  std::size_t name_bytes = 0;
  for (const FileChunk& chunk : chunks) {
    for (const FileRecord& record : chunk.records) self[record.parent] -= record.allocated;
    files += chunk.records.size();
    hard_links += chunk.hard_links.size();
    name_bytes += chunk.names.size();
  }
  for (const DirNode& dir : scan.dirs) name_bytes += dir.name.view().size() + 1;

  tree::TreeBuilder builder(scan.dirs.front().name.view(), self.front(), memory);
  builder.reserve(scan.dirs.size() + files, name_bytes, scan.dirs.size(), hard_links);
  builder.record_folder(tree::kRoot, scan.dirs.front().identity);
  builder.set_time_limit(time_limit);
  builder.set_times(tree::kRoot,
                    {.created = scan.dirs[0].created, .modified = scan.dirs[0].modified});
  // Scan ids put a parent before its children, as the builder wants.
  std::pmr::vector<NodeRef> refs(scan.dirs.size(), memory);
  refs[0] = tree::kRoot;
  for (std::size_t id = 1; id < scan.dirs.size(); ++id) {
    const DirNode& dir = scan.dirs[id];
    refs[id] = builder.add_dir(refs[dir.parent], dir.name.view(), self[id],
                               {.created = dir.created, .modified = dir.modified});
    builder.record_folder(refs[id], dir.identity);
  }
  // A directory that was not entered is in the tree too, empty: the page tells what it is.
  for (const SkippedMount& mount : scan.skipped_mounts) {
    builder.add_dir(refs[mount.parent], mount.name, 0,
                    {.created = mount.created, .modified = mount.modified});
  }
  free_storage(scan.dirs);
  free_storage(self);
  for (FileChunk& chunk : chunks) {
    const auto first = builder.size();
    for (const FileRecord& record : chunk.records) {
      builder.add_file(refs[record.parent], chunk.name(record), record.allocated, record.logical,
                       {.created = record.created, .modified = record.modified});
    }
    for (const HardLinkRecord& link : chunk.hard_links) {
      const auto node = NodeRef(static_cast<std::uint32_t>(first + link.record));
      builder.record_hard_link(node, {link.dev, link.file_id}, link.logical);
    }
    free_storage(chunk.hard_links);
    free_storage(chunk.records);
    free_storage(chunk.names);
  }
  free_storage(refs);
  return std::move(builder).build();
}

std::vector<NodeRef> nodes_of(const tree::Tree& tree, std::span<const std::string> paths) {
  std::vector<NodeRef> nodes;
  for (const std::string& path : paths) {
    if (const auto node = query::resolve(tree, path)) nodes.push_back(*node);
  }
  std::ranges::sort(nodes);
  return nodes;
}

}  // namespace maior::server
