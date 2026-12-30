#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "cli/summary.h"
#include "runner/probe.h"

namespace maior::runner {

// Tools are picked by name from a built-in list; there's deliberately no way to pass a path.
inline constexpr std::array<std::string_view, 6> kToolNames{"maior", "maior-files", "du",
                                                            "gdu",   "dua",         "pdu"};

[[nodiscard]] std::expected<std::string, std::string> parse_tool(std::string_view name);

struct ProbeRequest {};

// The most --cross paths a request may have.
inline constexpr std::size_t kMaxCross = 64;

struct ScanRequest {
  std::filesystem::path path;
  std::optional<std::size_t> files;
  std::optional<std::size_t> threads;
  std::vector<std::filesystem::path> cross;  // absolute
};

struct BenchRequest {
  std::filesystem::path path;
  std::size_t runs = 5;
  bool cold = false;
  std::optional<std::string> tool;
  std::optional<std::size_t> threads;
};

// The runner starts `maior serve` from its bundle and stops it when the client process ends.
struct ServeRequest {
  std::filesystem::path path;
  int client_pid = 0;
  std::optional<std::size_t> threads;
  std::optional<std::uint16_t> port;
  std::optional<std::string> public_url;
  // The client reads it from its token file: the runner, with its access, reads no file it names.
  std::optional<std::string> token;
  bool allow_delete = false;
  bool no_cache = false;
  std::vector<std::filesystem::path> cross;  // absolute
};

using Request = std::variant<ProbeRequest, ScanRequest, BenchRequest, ServeRequest>;

[[nodiscard]] std::string_view op_name(const Request& request);

// Closed schema: unknown ops and fields are rejected, not ignored.
[[nodiscard]] std::expected<Request, std::string> parse_request(std::string_view text);
[[nodiscard]] std::string request_json(const Request& request);

struct BenchResult {
  std::string report_stem;  // <date>-<time>; the client names its copy after it
  std::filesystem::path report_file;
};

struct ServeResult {
  std::string url;  // has the token
  int pid = 0;      // of the server
};

struct Response {
  bool ok = false;
  std::optional<std::string> op;  // nullopt if the request didn't parse
  std::optional<std::string> error;
  std::optional<bool> full_disk_access;
  std::optional<Access> access;
  std::string runner_version;
  std::string runner_commit;
  std::optional<cli::Summary> scan;
  std::optional<BenchResult> bench;
  std::optional<ServeResult> serve;
};

[[nodiscard]] std::string response_json(const Response& response);
[[nodiscard]] std::expected<Response, std::string> parse_response(std::string_view text);

}  // namespace maior::runner
