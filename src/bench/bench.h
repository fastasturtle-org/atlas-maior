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

struct MaiorCommand {
  std::filesystem::path program;
  std::vector<std::string> prefix{"scan"};
  std::string version;
  std::string label;  // "A", "B", ... when builds are compared: the tools are maior@A, ...
};

struct Config {
  std::filesystem::path path;
  Mode mode;
  std::optional<std::string> only_tool;
  MaiorCommand maior;                      // also counts the files and folders
  std::vector<MaiorCommand> other_builds;  // measured in the same rounds as maior
  std::optional<std::size_t> threads;
  std::string commit;
  std::string search_path{kFixedSearchPath};
};

struct Result {
  Report report;
  std::string stem;  // <date>-<time> of the start; names the report file
};

[[nodiscard]] std::string macos_version();
[[nodiscard]] std::string machine();

[[nodiscard]] std::vector<Found> find_tools(std::string_view search_path, std::string_view macos);

[[nodiscard]] std::string maior_version(const std::filesystem::path& program);

[[nodiscard]] std::expected<Result, std::string> run(const Config& config);

}  // namespace maior::bench
