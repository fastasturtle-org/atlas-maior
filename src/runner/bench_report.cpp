#include "runner/bench_report.h"

#include <format>
#include <fstream>
#include <sstream>

#include "bench/report.h"
#include "cli/summary.h"

namespace maior::runner {

std::expected<SavedReport, std::string> save_runner_report(const Response& response,
                                                           const std::filesystem::path& out_dir) {
  if (!response.ok) {
    return std::unexpected("the runner benchmark failed: " + response.error.value_or("no message"));
  }
  if (!response.bench) return std::unexpected("the runner answered without a benchmark result");
  const auto& source = response.bench->report_file;
  std::ifstream in(source, std::ios::binary);
  if (!in) return std::unexpected(std::format("cannot read {}", source.string()));
  std::stringstream text;
  text << in.rdbuf();
  // A report without this field didn't come from the runner's own run.
  if (!text.str().contains("| Full Disk Access of the runner |")) {
    return std::unexpected(
        std::format("the report {} does not state the access of the runner", source.string()));
  }
  const auto file = bench::write_new(out_dir, response.bench->report_stem, text.str());
  if (!file) {
    return std::unexpected("cannot write the report: " + cli::error_message(file.error()));
  }
  return SavedReport{.text = text.str(), .file = *file};
}

}  // namespace maior::runner
