#include "mft/protocol.h"

#include <algorithm>
#include <array>
#include <limits>
#include <unordered_set>

#include "scan/windows_links.h"
#include "util/utf8.h"

namespace maior::mft {
namespace {

std::string_view table_stage(ReaderExit reason) {
  switch (reason) {
    case ReaderExit::table:
      return "table";
    case ReaderExit::table_layout:
      return "table_layout";
    case ReaderExit::table_read:
      return "table_read";
    case ReaderExit::table_short_read:
      return "table_short_read";
    case ReaderExit::table_header:
      return "table_header";
    case ReaderExit::table_torn:
      return "table_torn";
    case ReaderExit::table_attributes:
      return "table_attributes";
    case ReaderExit::table_root:
      return "table_root";
    case ReaderExit::table_parent:
      return "table_parent";
    case ReaderExit::table_entries_limit:
      return "table_entries_limit";
    case ReaderExit::table_names_limit:
      return "table_names_limit";
    default:
      return {};
  }
}

bool valid_listings(const ReaderReport& report) {
  std::uint64_t primary = 0, entries = 0, elapsed_ns = 0;
  std::uint64_t shared = 0, unmatched = 0;
  for (const auto& count : report.listings.counts) {
    if (count.only > count.primary || count.primary > count.any || count.any > report.listed_dirs ||
        (!count.primary && (count.entries || count.elapsed_ns)))
      return false;
    // Secondary observations must belong to earlier, non-exclusive primary
    // listings. Each of those needs at least one later observation.
    const auto secondary = count.any - count.primary;
    if (secondary > shared) return false;
    unmatched -= std::min<std::uint64_t>(unmatched, secondary);
    unmatched += count.primary - count.only;
    shared += count.primary - count.only;
    primary += count.primary;
    entries += count.entries;
    if (count.elapsed_ns > UINT64_MAX - elapsed_ns) return false;
    elapsed_ns += count.elapsed_ns;
  }
  // An incomplete scope can include the last batch before the entry limit was checked.
  return primary == report.listed_dirs && !unmatched && elapsed_ns / 1000 <= report.scope_us &&
         (report.outcome != ReaderExit::success || entries <= kMaxEntries);
}

}  // namespace

std::string_view failure_code(std::uint32_t exit_code) {
  switch (static_cast<ReaderExit>(exit_code)) {
    case ReaderExit::channel:
      return "private_channel";
    case ReaderExit::volume:
      return "volume_unavailable";
    case ReaderExit::geometry:
      return "volume_changed";
    case ReaderExit::memory:
      return "memory_limit";
    case ReaderExit::index:
      return "index_unavailable";
    case ReaderExit::scope:
      return "scope_changed";
    case ReaderExit::timeout:
      return "reader_timeout";
    case ReaderExit::success:
      return "incomplete_metadata";
    default:
      return table_stage(static_cast<ReaderExit>(exit_code)).empty() ? "reader_failed"
                                                                     : "table_unavailable";
  }
}

bool accept_report(const ReaderReport& report, ScanDiagnostics& diagnostics) {
  constexpr std::string_view layouts[]{
      "unknown",         "simple",        "resident",    "external",         "geometry",
      "record_limit",    "first_read",    "first_fixup", "first_attributes", "first_data",
      "first_run",       "list_size",     "list_runs",   "list_read",        "list_value",
      "list_base",       "extent_number", "extent_read", "extent_fixup",     "extent_attributes",
      "extent_identity", "extent_runs",   "overlap",     "coverage"};
  static_assert(std::size(layouts) == static_cast<std::size_t>(Layout::coverage) + 1);
  const auto layout = static_cast<std::size_t>(report.layout);
  if (report.reserved || layout >= std::size(layouts) ||
      (report.layout > Layout::external && report.outcome != ReaderExit::table_layout))
    return false;
  const std::uint64_t visited =
      static_cast<std::uint64_t>(report.indexed_dirs) + report.listed_dirs + report.denied_dirs;
  if (visited > kMaxDirectories || !valid_listings(report)) return false;
  switch (report.outcome) {
    case ReaderExit::index:
      if (report.scope_us || visited) return false;
      diagnostics.stage = "index";
      break;
    case ReaderExit::scope:
      diagnostics.stage = "scope";
      break;
    case ReaderExit::success:
      if (!report.indexed_dirs) return false;
      diagnostics.stage = "complete";
      break;
    default: {
      const auto phase = table_stage(report.outcome);
      if (phase.empty() || report.index_us || report.scope_us || visited) return false;
      diagnostics.stage = phase;
      break;
    }
  }
  diagnostics.layout = layouts[layout];
  diagnostics.table_ms = static_cast<double>(report.table_us) / 1000;
  diagnostics.index_ms = static_cast<double>(report.index_us) / 1000;
  diagnostics.scope_ms = static_cast<double>(report.scope_us) / 1000;
  diagnostics.indexed_dirs = report.indexed_dirs;
  diagnostics.listed_dirs = report.listed_dirs;
  diagnostics.denied_dirs = report.denied_dirs;
  diagnostics.listings = report.listings;
  return true;
}

bool component(std::string_view name) {
  return !name.empty() && name.size() <= kMaxName && name != "." && name != ".." &&
         name.find_first_of("/\\:") == name.npos && !name.contains('\0') &&
         invalid_utf8_offset(name) == name.size();
}

bool valid_request(const Request& request, std::string_view path) {
  if (request.protocol != kProtocol || request.reserved ||
      request.measurement > Measurement::unbounded || !request.root_id ||
      request.path_size != path.size() || path.size() > kMaxRoot || path.size() < 3 ||
      path.substr(1, 2) != ":/" ||
      !((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z')))
    return false;
  path.remove_prefix(3);
  while (!path.empty()) {
    const auto slash = path.find('/');
    if (!component(path.substr(0, slash))) return false;
    if (slash == path.npos) break;
    path.remove_prefix(slash + 1);
    if (path.empty()) return false;
  }
  return true;
}

std::optional<ScanResult> receive(const Request& request, std::string_view root,
                                  const os::DirInfo& info, const ScanOptions& options,
                                  Receive read) {
  if (!valid_request(request, root) || info.file_id != request.root_id ||
      info.dev != request.volume)
    return std::nullopt;
  const auto memory = options.memory ? options.memory : std::pmr::get_default_resource();
  ScanResult result{.dirs = std::pmr::vector<DirNode>(memory), .reader = ScanReader::mft};
  result.dirs.push_back({.name = Name(root),
                         .own = {.allocated = info.allocated},
                         .created = info.created,
                         .modified = info.modified,
                         .identity = {info.dev, info.file_id}});
  if (options.file_mode) result.files.emplace();
  os::win::LinkIndex identities(memory);
  std::vector<bool> closed(1);
  std::unordered_set<std::uint64_t> seen{info.file_id};
  std::size_t pending = 1;
  std::size_t entries = 0;
  std::size_t bytes = 0;
  std::string previous;
  std::optional<std::uint32_t> group;
  std::array<char, kMaxName> buffer;
  for (;;) {
    Frame frame{};
    if (options.stop.stop_requested() || !read(&frame, sizeof(frame)) || frame.reserved ||
        frame.size > kMaxName || frame.parent >= closed.size())
      return std::nullopt;
    if (frame.type == Type::complete) {
      if (pending || group || frame.size || frame.id != request.root_id ||
          frame.logical != entries || frame.allocated != kProtocol)
        return std::nullopt;
      break;
    }
    if (closed[frame.parent] || (group && *group != frame.parent)) return std::nullopt;
    if (frame.type == Type::listed || frame.type == Type::denied) {
      if (frame.size || frame.id != result.dirs[frame.parent].identity.file_id) return std::nullopt;
      if (frame.type == Type::denied) {
        if (group || !frame.parent) return std::nullopt;
        result.errors.push_back({.kind = ErrorKind::read_dir,
                                 .path = result.dir_path(frame.parent),
                                 .error = std::make_error_code(std::errc::permission_denied)});
      }
      if (!result.files) identities.end_folder();
      closed[frame.parent] = true;
      --pending;
      previous.clear();
      group.reset();
      continue;
    }
    bytes += frame.size;
    if (++entries > kMaxEntries || bytes > kMaxNameBytes || !frame.id || !frame.size ||
        !read(buffer.data(), frame.size))
      return std::nullopt;
    const std::string_view name(buffer.data(), frame.size);
    if (!component(name) || name <= previous) return std::nullopt;
    previous = name;
    group = frame.parent;
    auto& own = result.dirs[frame.parent].own;
    if (frame.type == Type::folder) {
      if (frame.logical || closed.size() >= kMaxDirectories || !seen.insert(frame.id).second)
        return std::nullopt;
      ++own.dirs;
      if (!result.files) identities.folder(static_cast<std::uint32_t>(result.dirs.size()), name);
      closed.push_back(false);
      ++pending;
      result.dirs.push_back({.parent = frame.parent,
                             .name = Name(name),
                             .own = {.allocated = frame.allocated},
                             .created = frame.created,
                             .modified = frame.modified,
                             .identity = {info.dev, frame.id}});
    } else if (frame.type == Type::file) {
      ++own.files;
      identities.count(own, frame.parent, frame.allocated, frame.logical);
      if (result.files) {
        auto& chunks = *result.files;
        if (chunks.empty() || chunks.back().records.size() >= 32768) {
          chunks.emplace_back(memory);
          chunks.back().records.reserve(32768);
          identities.new_chunk(32768);
        }
        identities.add(frame.id);
        auto& chunk = chunks.back();
        chunk.records.push_back({.allocated = frame.allocated,
                                 .logical = frame.logical,
                                 .parent = frame.parent,
                                 .name_offset = static_cast<std::uint32_t>(chunk.names.size()),
                                 .created = frame.created,
                                 .modified = frame.modified});
        chunk.names.append(name);
        chunk.names.push_back('\0');
      } else {
        identities.summary(frame.id, frame.parent, name, frame.allocated, frame.logical);
      }
    } else
      return std::nullopt;
  }
  if (!identities.collect(options.stop) || !identities.resolve(result, options.stop))
    return std::nullopt;
  for (auto& dir : result.dirs) dir.total = dir.own;
  for (std::size_t i = result.dirs.size() - 1; i > 0; --i) {
    auto& dir = result.dirs[i];
    result.dirs[dir.parent].total.add(dir.total);
  }
  std::ranges::sort(result.errors, {}, &ScanError::path);
  return result;
}
}  // namespace maior::mft
