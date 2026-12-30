#include "scan/windows_mft_scope.h"

#include <algorithm>
#include <chrono>
#include <unordered_set>

#include "scan/windows_util.h"

namespace maior::os::win {
namespace {

using mft::Child;
using mft::Frame;
using mft::Type;

std::optional<Dir> open_root(std::string_view path) {
  auto dir = Dir::open(std::string(path.substr(0, 3)));
  if (!dir) return {};
  path.remove_prefix(3);
  while (!path.empty()) {
    const auto at = path.find('/');
    dir = dir->open_at(std::string(path.substr(0, at)).c_str());
    if (!dir) return {};
    if (at == path.npos) break;
    path.remove_prefix(at + 1);
  }
  return std::move(*dir);
}

bool live_children(const Dir& dir, EntryBuffer& buffer, std::vector<Child>& out) {
  out.clear();
  bool failed = false;
  auto result = dir.read_entries(buffer, [&](const std::expected<Entry, EntryError>& item) {
    if (!item || !item->file_id || !mft::component(item->name) || out.size() >= (1u << 20)) {
      failed = true;
      return;
    }
    out.push_back({.frame = {.id = item->file_id,
                             .allocated = item->allocated,
                             .logical = item->logical,
                             .created = item->created,
                             .modified = item->modified,
                             .type = item->kind == Kind::dir ? Type::folder : Type::file},
                   .name = std::string(item->name)});
  });
  return result.has_value() && !failed;
}

struct Next {
  std::uint32_t number;
  std::uint64_t id;
  std::string name;
};
struct Level {
  Dir directory;
  std::vector<Next> children;
};

}  // namespace

bool send_scope(const mft::Request& request, std::string_view root, const mft::Catalog& catalog,
                mft::Emit emit, FunctionRef<bool()> cancelled, mft::ReaderReport* report) {
  if (!mft::valid_request(request, root) || cancelled()) return false;
  auto top = open_root(root);
  if (!top) return false;
  std::unordered_set<std::uint64_t> seen{request.root_id};
  std::vector<Level> levels;
  EntryBuffer buffer;
  std::uint64_t entries = 0;
  std::size_t names = 0;
  std::uint32_t dirs = 1;
  mft::ReaderReport scratch;
  auto& stats = report ? *report : scratch;
  const auto visit = [&](Dir directory, std::uint32_t number, std::uint64_t id) -> bool {
    auto info = directory.info();
    if (!info || info->dev != request.volume || info->file_id != id || cancelled()) return false;
    std::vector<Child> children;
    ListingMask reasons = 0;
    if (catalog.children(*info, children, &reasons)) {
      ++stats.indexed_dirs;
    } else {
      ++stats.listed_dirs;
      using Clock = std::chrono::steady_clock;
      const auto start = report ? Clock::now() : Clock::time_point{};
      const bool ok = live_children(directory, buffer, children);
      if (report) {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
        report->listings.record(reasons, static_cast<std::uint32_t>(children.size()),
                                static_cast<std::uint64_t>(ns.count()));
      }
      if (!ok) return false;
    }
    std::ranges::sort(children, {}, &Child::name);
    std::string previous;
    std::vector<Next> more;
    for (auto& child : children) {
      auto& frame = child.frame;
      names += child.name.size();
      if (++entries > mft::kMaxEntries || names > mft::kMaxNameBytes || child.name == previous ||
          !mft::component(child.name))
        return false;
      frame.parent = number;
      frame.size = static_cast<std::uint16_t>(child.name.size());
      if (!emit(frame, child.name)) return false;
      previous = child.name;
      if (frame.type == Type::folder) {
        if (dirs >= mft::kMaxDirectories || !seen.insert(frame.id).second) return false;
        more.push_back({dirs++, frame.id, std::move(child.name)});
      }
    }
    if (!emit(Frame{.id = id, .parent = number, .type = Type::listed}, {})) return false;
    if (!more.empty()) levels.push_back({std::move(directory), std::move(more)});
    return true;
  };
  if (!visit(std::move(*top), 0, request.root_id)) return false;
  while (!levels.empty()) {
    if (cancelled() || levels.size() > 2048) return false;
    auto& level = levels.back();
    auto child = std::move(level.children.back());
    level.children.pop_back();
    auto opened = level.directory.open_at(child.name.c_str());
    if (level.children.empty()) levels.pop_back();
    if (opened) {
      if (!visit(std::move(*opened), child.number, child.id)) return false;
    } else {
      if (opened.error() != std::errc::permission_denied &&
          opened.error().value() != ERROR_SHARING_VIOLATION)
        return false;
      ++stats.denied_dirs;
      if (!emit(Frame{.id = child.id, .parent = child.number, .type = Type::denied}, {}))
        return false;
    }
  }
  if (!stats.indexed_dirs || cancelled()) return false;
  // Do not let a moved root turn the completed result into a different scan.
  auto still = open_root(root);
  if (!still) return false;
  auto info = still->info();
  if (!info || info->dev != request.volume || info->file_id != request.root_id) return false;
  return emit(Frame{.id = request.root_id,
                    .allocated = mft::kProtocol,
                    .logical = entries,
                    .type = Type::complete},
              {});
}
}  // namespace maior::os::win
