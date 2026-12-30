#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "mft/reader.h"
#include "scan/os.h"
#include "scan/scan.h"

namespace maior::mft {

// One request and one stream on the same machine. No raw records, paths or variable
// length fields other than the requested root and one child name per entry.
constexpr std::uint32_t kProtocol = 0x0454464d;
constexpr std::size_t kMaxRoot = 98304;
constexpr std::size_t kMaxName = 1020;
constexpr std::uint32_t kMaxDirectories = 4 * 1024 * 1024;
constexpr std::size_t kMaxEntries = 16 * 1024 * 1024;
constexpr std::size_t kMaxNameBytes = 512 * 1024 * 1024;

// The helper's exit status describes a failed stage without exposing OS text or metadata.
enum class ReaderExit : std::uint32_t {
  success = 0,
  failed = 1,
  channel = 10,
  volume,
  geometry,
  memory,
  table,
  index,
  scope,
  timeout,
  table_layout,
  table_read,
  table_short_read,
  table_header,
  table_torn,
  table_attributes,
  table_root,
  table_parent,
  table_entries_limit,
  table_names_limit
};
[[nodiscard]] std::string_view failure_code(std::uint32_t exit_code);

enum class Measurement : std::uint16_t { none, timed, unbounded };

struct Request {
  std::uint64_t root_id;
  std::int32_t volume;
  std::uint32_t protocol = kProtocol;
  std::uint32_t path_size;
  Measurement measurement = Measurement::none;
  std::uint16_t reserved = 0;
};
static_assert(sizeof(Request) == 24);

// A diagnostic reply adds one fixed-size trailer after the zero-length block.
// The counts describe only directories visited under the caller's token.
struct ReaderReport {
  std::uint64_t table_us = 0;
  std::uint64_t index_us = 0;
  std::uint64_t scope_us = 0;
  std::uint32_t indexed_dirs = 0;
  std::uint32_t listed_dirs = 0;
  std::uint32_t denied_dirs = 0;
  ReaderExit outcome = ReaderExit::success;
  Layout layout = Layout::unknown;
  std::uint32_t reserved = 0;
  ListingBreakdown listings{};
};
static_assert(sizeof(ReaderReport) == 48 + 24 * kListingReasons);
[[nodiscard]] bool accept_report(const ReaderReport& report, ScanDiagnostics& diagnostics);

enum class Type : std::uint8_t { file, folder, listed, denied, complete };
struct Frame {
  std::uint64_t id = 0;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  std::uint32_t parent = 0;
  std::uint16_t size = 0;
  Type type = Type::file;
  std::uint8_t reserved = 0;
};
static_assert(sizeof(Frame) == 40);

[[nodiscard]] bool component(std::string_view name);
[[nodiscard]] bool valid_request(const Request& request, std::string_view path);
using Receive = FunctionRef<bool(void*, std::size_t)>;
using Emit = FunctionRef<bool(const Frame&, std::string_view)>;

// A frame is accepted only from a verified helper. An unfinished stream cannot become a map.
[[nodiscard]] std::optional<ScanResult> receive(const Request& request, std::string_view root,
                                                const os::DirInfo& info, const ScanOptions& options,
                                                Receive read);

}  // namespace maior::mft
