#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "bench/report.h"
#include "bench/tools.h"

namespace maior::bench {

// Fixed instead of $PATH, so a direct run and a runner run measure the same binaries.
inline constexpr std::string_view kFixedSearchPath =
    "/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin";

struct Build {
  std::filesystem::path program;
  std::string version;
};

[[nodiscard]] Build identify_build(const std::filesystem::path& program);

struct Config {
  std::filesystem::path path;
  Mode mode;
  std::optional<std::string> only_tool;
  std::vector<Build> builds;  // measured together, the first also counts files and folders
  std::optional<std::size_t> threads;
  std::string commit;
};

struct Result {
  Report report;
  std::string stem;  // <date>-<time> of the start; names the report file
};

[[nodiscard]] std::string macos_version();
[[nodiscard]] std::string machine();

[[nodiscard]] std::vector<Found> find_tools(std::string_view macos);

[[nodiscard]] std::expected<Result, std::string> run(const Config& config);

}  // namespace maior::bench
