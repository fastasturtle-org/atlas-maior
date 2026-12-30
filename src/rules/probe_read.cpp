#include "rules/probe_read.h"

#include <algorithm>
#include <string>
#include <utility>

#include "rules/pattern.h"
#include "scan/os.h"

namespace maior::rules {
namespace {

std::error_code refused() { return std::make_error_code(std::errc::operation_not_permitted); }

}  // namespace

ProbeIo disk_probe_io(const tree::Tree& tree, std::string home,
                      std::span<const tree::NodeRef> not_entered) {
  ProbeIo io;
  io.read_head = [&tree, not_entered](
                     tree::NodeRef place,
                     std::string_view file) -> std::expected<std::string, std::error_code> {
    std::vector<tree::NodeRef> parts = tree.ancestors(place);
    parts.push_back(place);
    for (const tree::NodeRef part : parts) {
      if (std::ranges::binary_search(not_entered, part)) return std::unexpected(refused());
    }
    auto dir = os::Dir::open(std::string(tree.name(tree::kRoot)));
    if (!dir) return std::unexpected(dir.error());
    const auto root = dir->info();
    if (!root) return std::unexpected(root.error());
    for (std::size_t i = 1; i < parts.size(); ++i) {
      auto next = dir->open_at(std::string(tree.name(parts[i])).c_str());
      if (!next) return std::unexpected(next.error());
      const auto info = next->info();
      if (!info || info->dev != root->dev) return std::unexpected(refused());
      dir = std::move(next);
    }
    return dir->read_head_at(std::string(file).c_str(), kProbeHead, root->dev);
  };
  io.exists = [home = std::move(home)](std::string_view path) -> std::optional<bool> {
    // Only below the home folder; the caller checked the form of the path.
    auto dir = os::Dir::open(home);
    if (!dir) return std::nullopt;
    const auto top = dir->info();
    if (!top) return std::nullopt;
    const std::vector<std::string_view> parts = path_parts(path.substr(home.size()));
    for (std::size_t i = 0; i < parts.size(); ++i) {
      const auto entry = dir->stat_at(std::string(parts[i]));
      if (!entry) {
        const auto error = entry.error();
        if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory) {
          return false;
        }
        return std::nullopt;
      }
      if (i + 1 == parts.size()) return true;
      if (entry->kind == os::Kind::symlink || entry->dev != top->dev) return std::nullopt;
      if (entry->kind != os::Kind::dir) return false;
      auto next = dir->open_at(std::string(parts[i]).c_str());
      if (!next) return std::nullopt;
      dir = std::move(next);
    }
    return std::nullopt;
  };
  return io;
}

}  // namespace maior::rules
