#include "bench/report.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <set>

#include "scan/os.h"
#include "scan/timing.h"

namespace maior::bench {
namespace {

constexpr std::string_view kNotes =
    "\nWall time is measured from the start of the process to its exit, with a clock that "
    "counts sleep (`CLOCK_MONOTONIC_RAW`). A run where it differs from the awake time "
    "(`CLOCK_UPTIME_RAW`) by more than {} s is invalid (the system slept) and is not used for "
    "median, min and max. A run whose system CPU is more than {} times the median of the "
    "valid runs of its tool, and at least {} s above it, is disturbed (other load on the Mac; "
    "needs {} valid runs): it is listed with its wall time but is not used for the stats either. "
    "Peak memory is `ru_maxrss` from `wait4`. User and system CPU are the medians of `ru_utime` "
    "and `ru_stime` from `wait4` (all threads of the tool). Output of each tool is discarded.\n";

double median(std::vector<double> values) {
  std::ranges::sort(values);
  const std::size_t n = values.size();
  return n % 2 == 1 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

std::string exit_codes(const std::vector<Sample>& samples) {
  std::set<std::string> codes;
  for (const Sample& s : samples) codes.insert(s.code ? std::to_string(*s.code) : "signal");
  std::string text;
  for (const std::string& code : codes) text += (text.empty() ? "" : ", ") + code;
  return text;
}

std::string escape(std::string_view value) {
  std::string out;
  for (const char c : value) {
    if (c == '|') {
      out += "\\|";
    } else {
      out += c == '\n' ? ' ' : c;
    }
  }
  return out;
}

template <class... Args>
void add(std::string& out, std::format_string<Args...> format, Args&&... args) {
  std::format_to(std::back_inserter(out), format, std::forward<Args>(args)...);
}

}  // namespace

std::vector<bool> disturbed(const std::vector<Sample>& samples) {
  std::vector<bool> marks(samples.size(), false);
  std::vector<double> system;
  for (const Sample& s : samples) {
    if (!s.slept) system.push_back(s.system);
  }
  if (system.size() < kDisturbedMinRuns) return marks;
  const double usual = median(std::move(system));
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const Sample& s = samples[i];
    marks[i] =
        !s.slept && s.system > usual * kDisturbedFactor && s.system - usual >= kDisturbedSeconds;
  }
  return marks;
}

std::optional<Stats> stats(const std::vector<Sample>& samples) {
  std::vector<double> wall;
  std::vector<double> user;
  std::vector<double> system;
  std::uint64_t peak = 0;
  const std::vector<bool> left_out = disturbed(samples);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const Sample& s = samples[i];
    if (s.slept || left_out[i]) continue;
    wall.push_back(s.wall);
    user.push_back(s.user);
    system.push_back(s.system);
    peak = std::max(peak, s.max_rss);
  }
  if (wall.empty()) return std::nullopt;
  return Stats{
      .median = median(wall),
      .min = std::ranges::min(wall),
      .max = std::ranges::max(wall),
      .peak = peak,
      .user_median = median(user),
      .system_median = median(system),
  };
}

std::vector<std::pair<std::string_view, std::string>> Report::fields() const {
  const std::string mode_text =
      mode.cold ? std::string(
                      "cold (1 measured run, no warm-up; the owner cleared the file "
                      "cache before)")
                : std::format(
                      "warm (1 warm-up run of each tool, then {} rounds; each round runs "
                      "each tool one time, every second round in reverse order)",
                      mode.runs);
  std::string versions;
  for (const Row& row : rows) {
    add(versions, "{}{}: {}", versions.empty() ? "" : "; ", row.name, row.version);
  }
  std::vector<std::pair<std::string_view, std::string>> list{
      {"Date", date},
      {"Path", path},
      {"Mode", mode_text},
      {"Files counted by maior", std::to_string(files)},
      {"Directories counted by maior", std::to_string(dirs)},
      {"maior errors", std::to_string(maior_errors)},
      {"maior commit", commit},
      {"maior threads", maior_threads},
      {"Tool versions", versions},
      {"Machine", machine},
      {"macOS", macos},
  };
  if (!mode.cold) {
    std::string marked;
    std::size_t total = 0;
    for (const Row& row : rows) {
      const auto count = std::ranges::count(disturbed(row.samples), true);
      if (count == 0) continue;
      total += static_cast<std::size_t>(count);
      add(marked, "{}{} {}", marked.empty() ? "" : ", ", row.name, count);
    }
    list.emplace_back("Disturbed runs",
                      total == 0 ? std::string("none")
                                 : std::format("{} ({}): system CPU far above the usual; not "
                                               "used for the stats",
                                               total, marked));
  }
  if (runner_access) {
    list.emplace_back("Full Disk Access of the runner", *runner_access ? "present" : "not present");
  }
  return list;
}

std::string Report::render() const {
  std::string out;
  add(out, "# Atlas Maior benchmark ({}), {}\n\n", mode.cold ? "cold" : "warm", date);
  out += "| Field | Value |\n|---|---|\n";
  for (const auto& [label, value] : fields()) add(out, "| {} | {} |\n", label, escape(value));

  out +=
      "\n## Results\n\n"
      "| Tool | Runs | Median (s) | Min (s) | Max (s) | Peak memory (MiB) | User CPU (s) | "
      "System CPU (s) | Exit codes |\n"
      "|---|---:|---:|---:|---:|---:|---:|---:|---|\n";
  for (const Row& row : rows) {
    const auto invalid =
        static_cast<std::size_t>(std::ranges::count_if(row.samples, &Sample::slept));
    const std::vector<bool> marks = disturbed(row.samples);
    std::string walls;
    for (std::size_t i = 0; i < marks.size(); ++i) {
      if (marks[i]) add(walls, "{}{:.3f} s", walls.empty() ? "" : ", ", row.samples[i].wall);
    }
    const auto busy = static_cast<std::size_t>(std::ranges::count(marks, true));
    std::string notes;
    if (invalid > 0) add(notes, "{} invalid: system slept", invalid);
    if (busy > 0) add(notes, "{}{} disturbed: {}", notes.empty() ? "" : "; ", busy, walls);
    const std::size_t used = row.samples.size() - invalid - busy;
    const std::string runs =
        notes.empty() ? std::to_string(used) : std::format("{} ({})", used, notes);
    if (const auto st = stats(row.samples)) {
      add(out, "| {} | {} | {:.3f} | {:.3f} | {:.3f} | {:.1f} | {:.2f} | {:.2f} | {} |\n", row.name,
          runs, st->median, st->min, st->max, static_cast<double>(st->peak) / (1024.0 * 1024.0),
          st->user_median, st->system_median, exit_codes(row.samples));
    } else {
      add(out, "| {} | {} | - | - | - | - | - | - | {} |\n", row.name, runs,
          exit_codes(row.samples));
    }
  }
  for (const Skipped& tool : skipped) {
    add(out, "| {} | skipped: {} | - | - | - | - | - | - | - |\n", tool.name, escape(tool.reason));
  }

  out += "\n## Commands\n\n";
  for (const Row& row : rows) add(out, "- {}: `{}`\n", row.name, row.command);
  add(out, kNotes, kSleepLimitSeconds, kDisturbedFactor, kDisturbedSeconds, kDisturbedMinRuns);
  return out;
}

std::expected<std::filesystem::path, std::error_code> write_new(const std::filesystem::path& dir,
                                                                std::string_view stem,
                                                                std::string_view text) {
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  if (error) return std::unexpected(error);
  for (int n = 1;; ++n) {
    const std::string name = n == 1 ? std::format("{}.md", stem) : std::format("{}-{}.md", stem, n);
    const std::filesystem::path path = dir / name;
    const auto written = os::write_new_file(path, text);
    if (written) return path;
    if (written.error() != std::errc::file_exists) return std::unexpected(written.error());
  }
}

}  // namespace maior::bench
