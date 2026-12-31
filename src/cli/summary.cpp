#include "cli/summary.h"

#include <filesystem>
#include <format>

#include "scan/timing.h"

namespace maior::cli {
namespace {

// generic_string() folds repeated slashes on libstdc++ but not on libc++. Keep ".." after
// a symlink: lexically_normal() could send the scan to a different directory.
std::string scan_root(const std::string& path) {
  if constexpr (std::filesystem::path::preferred_separator != '/') {
    return path;
  } else {
    if (!path.contains("//")) return path;
    std::filesystem::path root;
    for (const auto& part : std::filesystem::path(path)) root /= part;
    return root.generic_string();
  }
}

double ms_between(std::uint64_t before_us, std::uint64_t after_us) {
  return after_us > before_us ? static_cast<double>(after_us - before_us) / 1000.0 : 0.0;
}

}  // namespace

CpuUsage CpuUsage::between(const os::Usage& before, const os::Usage& after) {
  return CpuUsage{
      .user_ms = ms_between(before.user_us, after.user_us),
      .system_ms = ms_between(before.system_us, after.system_us),
      .peak_memory_bytes = after.max_rss,
  };
}

Summary make_summary(const ScanResult& result, std::string_view path, double elapsed_ms,
                     std::optional<std::size_t> files) {
  Summary summary{
      .path = std::filesystem::path(path).generic_string(),
      .elapsed_ms = elapsed_ms,
      .shared_clones = result.shared_clones,
      .root = result.root().total,
      .root_own = result.root().own,
  };
  if (result.reader == ScanReader::mft || !result.fallback.empty()) {
    summary.reader = result.reader;
    summary.fallback = result.fallback;
    summary.approval_ms = result.approval_ms;
  }
  for (const std::uint32_t id : result.children(0)) {
    const DirNode& node = result.dirs[id];
    summary.children.push_back({.name = std::string(node.name.view()), .totals = node.total});
  }
  if (files) {
    auto& largest = summary.largest_files.emplace();
    for (const FileInfo& file : result.largest_files(*files)) {
      largest.push_back({.path = file.path.generic_string(), .allocated = file.allocated});
    }
  }
  for (const SkippedMount& mount : result.skipped_mounts) {
    summary.skipped_mounts.push_back(mount.path.generic_string());
  }
  for (const ScanError& error : result.errors) {
    summary.errors.push_back({
        .kind = error.kind == ErrorKind::read_dir ? "read_dir" : "entry",
        .path = error.path.generic_string(),
        .message = error_message(error.error),
    });
  }
  return summary;
}

std::expected<Summary, std::error_code> scan_summary(const std::string& path,
                                                     const ScanOptions& options,
                                                     std::optional<std::size_t> files) {
  const std::string root = scan_root(path);
  const auto before = os::self_usage();
  const Timer timer;
  const auto result = scan(root, options);
  if (!result) return std::unexpected(result.error());
  const Span span = timer.elapsed();
  const auto after = os::self_usage();
  Summary summary = make_summary(*result, root, span.wall * 1000.0, files);
  summary.system_slept = span.slept();
  if (before && after) summary.usage = CpuUsage::between(*before, *after);
  return summary;
}

std::string error_message(std::error_code error) {
  return std::format("{} (os error {})", error.message(), error.value());
}

}  // namespace maior::cli
