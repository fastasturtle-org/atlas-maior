#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace maior::bench {

struct Sample {
  double wall = 0;  // s
  std::uint64_t max_rss = 0;
  std::optional<int> code;  // nullopt: killed by a signal
  double user = 0;          // s
  double system = 0;        // s
  bool slept = false;       // clocks disagree; left out of the stats
};

struct Mode {
  bool cold = false;     // one timed run of one tool, no warm-up
  std::size_t runs = 1;  // warm mode only
};

struct Row {
  std::string name;
  std::string version;
  std::string command;
  std::vector<Sample> samples;
};

struct Skipped {
  std::string name;
  std::string reason;
};

struct Report {
  std::string date;
  std::string path;
  Mode mode;
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t maior_errors = 0;
  std::string commit;
  std::string maior_threads;
  std::string machine;
  std::string macos;
  std::vector<Row> rows;
  std::vector<Skipped> skipped;
  std::optional<bool> runner_access;  // only set when the runner did the run

  [[nodiscard]] std::vector<std::pair<std::string_view, std::string>> fields() const;
  [[nodiscard]] std::string render() const;
};

struct Stats {
  double median = 0;
  double min = 0;
  double max = 0;
  std::uint64_t peak = 0;
  double user_median = 0;
  double system_median = 0;
};

// A run is disturbed when its system CPU is more than kDisturbedFactor times the median of the
// runs of its tool where the Mac did not sleep, and at least kDisturbedSeconds above it. Other
// load on the Mac (an IDE that walks files) shows this way. Only with kDisturbedMinRuns such runs.
inline constexpr double kDisturbedFactor = 1.5;
inline constexpr double kDisturbedSeconds = 0.1;
inline constexpr std::size_t kDisturbedMinRuns = 3;
[[nodiscard]] std::vector<bool> disturbed(const std::vector<Sample>& samples);

// Skips samples where the Mac slept and disturbed ones; nullopt if nothing is left.
[[nodiscard]] std::optional<Stats> stats(const std::vector<Sample>& samples);

// <stem>.md, else <stem>-2.md, -3.md, ...: an old report is never overwritten.
[[nodiscard]] std::expected<std::filesystem::path, std::error_code> write_new(
    const std::filesystem::path& dir, std::string_view stem, std::string_view text);

}  // namespace maior::bench
