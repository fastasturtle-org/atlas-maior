#include "server/system.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <print>
#include <string>
#include <system_error>
#include <utility>

#include "scan/cross.h"
#include "scan/os.h"
#include "scan/track.h"
#include "server/scan_tree.h"
#include "util/utf8.h"

namespace maior::server {
namespace {
bool access_denied(const ScanError& issue) {
  return issue.error == std::errc::permission_denied ||
         issue.error == std::errc::operation_not_permitted;
}
}  // namespace

std::vector<api::ReadError> read_error_sample(std::span<const ScanError> errors) {
  // Status is polled repeatedly. Keep whole paths only, even on a deep tree.
  std::vector<api::ReadError> sample;
  std::size_t remaining = 4096;
  for (const ScanError& issue : errors) {
    if (sample.size() == 20) break;
    auto path = to_utf8_lossy(issue.path.generic_string());
    if (path.size() > remaining) break;
    remaining -= path.size();
    sample.push_back({.path = std::move(path),
                      .listing = issue.kind == ErrorKind::read_dir,
                      .denied = access_denied(issue)});
  }
  return sample;
}

ScanFunction disk_scanner(std::optional<std::size_t> threads, std::vector<std::string> cross,
                          ScanReader first) {
  return [threads, cross = std::move(cross), first](
             const std::string& root, ScanProgress& progress,
             std::stop_token stop) mutable -> std::expected<ScanOutcome, std::string> {
    // Only the explicit launch may request elevation. HTTP rescans use the walk.
    const auto reader = std::exchange(first, ScanReader::walk);
    const bool adding = progress.opened_mount.has_value();
    CrossPlan plan;
    if (!adding) {
      plan = plan_crossings(root, cross);
      for (const auto& point : progress.added_mounts) {
        if (!plan.find(point.name, point.parent_dev, point.parent_id)) plan.points.push_back(point);
      }
    }
    for (const std::string& warning : plan.warnings) std::print(stderr, "maior: {}\n", warning);
    const auto started = std::chrono::system_clock::now().time_since_epoch();
    const UnixTime limit =
        add_seconds(to_unix_time(std::chrono::duration_cast<std::chrono::seconds>(started).count()),
                    kFutureSlack);
    auto result = scan(root, ScanOptions{.threads = threads,
                                         .file_mode = true,
                                         .progress = &progress,
                                         .memory = os::page_memory(),
                                         .stop = stop,
                                         .cross = &plan,
                                         .tracker = progress.tracker,
                                         .reader = reader});
    if (!result) {
      return std::unexpected(std::format("cannot scan {}: {}", root, result.error().message()));
    }
    if (adding) {
      for (const auto& error : result->errors) {
        if (error.kind == ErrorKind::read_dir && error.path == root)
          return std::unexpected(
              std::format("could not read the mounted folder: {}", error.error.message()));
      }
    }
    if (progress.tracker != nullptr) progress.tracker->end(*result);
    std::vector<std::string> not_entered;
    std::vector<api::MountIdentity> skipped;
    for (const SkippedMount& mount : result->skipped_mounts) {
      std::print(stderr, "maior: {}\n", not_entered_line(mount.path.generic_string()));
      not_entered.push_back(mount.path.generic_string());
      skipped.push_back({not_entered.back(), mount.identity, mount.mount_id});
    }
    std::vector<api::CrossedMount> crossed;
    for (const auto id : result->crossed_mounts) {
      const auto path = result->dir_path(id);
      const bool added = std::ranges::contains(progress.added_mounts, path, &CrossPoint::path);
      crossed.push_back({path.generic_string(), result->dirs[id].total.allocated, added});
    }
    std::ranges::sort(crossed, {}, &api::CrossedMount::path);
    const std::uint64_t errors = result->errors.size();
    const bool mft = result->reader == ScanReader::mft;
    auto fallback = std::move(result->fallback);
    const auto denied = std::ranges::count_if(result->errors, access_denied);
    const bool shared_clones = result->shared_clones;
    auto read_errors = read_error_sample(result->errors);
    tree::Tree tree = tree_from_scan(std::move(*result), os::page_memory(), limit);
    if (stop.stop_requested()) return std::unexpected(std::format("the scan of {} stopped", root));
    auto nodes = nodes_of(tree, not_entered);
    return ScanOutcome{.tree = std::move(tree),
                       .errors = errors,
                       .not_entered = std::move(nodes),
                       .mft = mft,
                       .fallback = std::move(fallback),
                       .denied = denied,
                       .shared_clones = shared_clones,
                       .read_errors = std::move(read_errors),
                       .crossed_mounts = std::move(crossed),
                       .skipped_mounts = std::move(skipped)};
  };
}

std::optional<api::Volume> volume_of(const std::string& path) {
  const auto space = os::volume_space(path.c_str());
  if (!space) return std::nullopt;
  return api::Volume{.total = space->total, .free = space->available};
}

bool reveal_in_finder(const std::string& path) { return os::reveal_path(path); }

bool open_in_browser(const std::string& url, std::stop_token stop) {
  return os::open_url(url, stop);
}

}  // namespace maior::server
