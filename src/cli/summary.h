#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "scan/os.h"
#include "scan/scan.h"

namespace maior::cli {

struct CpuUsage {
  double user_ms = 0;
  double system_ms = 0;
  std::uint64_t peak_memory_bytes = 0;

  [[nodiscard]] static CpuUsage between(const os::Usage& before, const os::Usage& after);
};

struct ChildSummary {
  std::string name;
  Totals totals;
};

struct FileSummary {
  std::string path;
  std::uint64_t allocated = 0;
};

struct ErrorSummary {
  std::string kind;
  std::string path;
  std::string message;
};

struct Summary {
  std::string path;
  double elapsed_ms = 0;
  bool system_slept = false;
  bool shared_clones = false;
  std::optional<CpuUsage> usage;
  Totals root;
  Totals root_own;
  std::vector<ChildSummary> children;
  std::optional<std::vector<FileSummary>> largest_files;
  std::vector<ErrorSummary> errors;
  std::vector<std::string> skipped_mounts;
  std::vector<std::string> warnings;  // of --cross, for the runner client
  std::optional<ScanReader> reader;
  std::string fallback;
  double approval_ms = 0;
};

// files: how many of the largest files to list; nullopt outside file mode.
[[nodiscard]] Summary make_summary(const ScanResult& result, std::string_view path,
                                   double elapsed_ms, std::optional<std::size_t> files);

// Scans the path and sums it up, with the wall time, the CPU time and a sleep of the Mac. Fails
// as scan() does.
[[nodiscard]] std::expected<Summary, std::error_code> scan_summary(
    const std::string& path, const ScanOptions& options, std::optional<std::size_t> files);

[[nodiscard]] std::string error_message(std::error_code error);

}  // namespace maior::cli
