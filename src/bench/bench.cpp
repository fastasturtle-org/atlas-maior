#include "bench/bench.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <format>
#include <print>

#include "cli/summary.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "util/json_value.h"

namespace maior::bench {
namespace {

struct Counts {
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t errors = 0;
};

std::string local_time(const char* format, std::time_t time) {
  const std::tm parts = os::local_time(time);
  std::array<char, 64> text{};
  const std::size_t size = std::strftime(text.data(), text.size(), format, &parts);
  return {text.data(), size};
}

std::vector<Tool> maior_tools(const Config& config) {
  std::vector<std::string> common;
  if (config.threads) common = {"--threads", std::to_string(*config.threads)};
  std::vector<std::string> files = common;
  files.insert(files.end(), {"--files", "10"});
  std::vector<Tool> tools;
  for (std::size_t i = 0; i < config.builds.size(); ++i) {
    const auto& [program, version] = config.builds[i];
    std::string label;
    if (config.builds.size() > 1) label = std::format("@{}", static_cast<char>('A' + i));
    tools.push_back({"maior" + label, program, {"scan"}, common, version});
    tools.push_back({"maior-files" + label, program, {"scan"}, files, version + " (file mode)"});
  }
  return tools;
}

// "maior@A" is a maior tool.
std::string_view kind_of(const Tool& tool) {
  return std::string_view(tool.name).substr(0, tool.name.find('@'));
}

// Called after the timed runs so this extra scan can't warm the cache for them.
std::expected<Counts, std::string> maior_counts(const Config& config) {
  const auto& first = config.builds.front();
  std::vector<std::string> argv{first.program.string(), "scan", config.path.string(), "--json"};
  if (config.threads) argv.insert(argv.end(), {"--threads", std::to_string(*config.threads)});
  const auto output = os::run_command(argv, os::Output::inherit);
  if (!output) return std::unexpected("cannot run maior: " + cli::error_message(output.error()));
  if (output->status.code != 0) {
    return std::unexpected(
        std::format("maior scan failed: exit code {}", output->status.code.value_or(-1)));
  }
  const auto json = parse_json(output->text);
  if (!json) return std::unexpected("bad maior JSON: " + json.error());
  // Compared builds can omit counters. Keep the zero default for each unavailable count.
  JsonFields summary(&*json);
  JsonFields root(summary.get("root"));
  return Counts{
      .files = root.count("files"),
      .dirs = root.count("dirs"),
      .errors = summary.count("error_count"),
  };
}

void print_progress(const Tool& tool, std::size_t round, std::size_t rounds, const Sample& s) {
  std::print(stderr,
             "{}: run {}/{}: {:.3f} s, {:.1f} MiB, user {:.2f} s, system {:.2f} s, exit {}{}\n",
             tool.name, round, rounds, s.wall, static_cast<double>(s.max_rss) / 1048576.0, s.user,
             s.system, s.code ? std::to_string(*s.code) : "signal",
             s.slept ? " INVALID: system slept" : "");
}

}  // namespace

std::string macos_version() {
  const auto version = os::sysctl_text("kern.osproductversion");
  const auto build = os::sysctl_text("kern.osversion");
  if (!version) return "unknown";
  return build ? std::format("{} ({})", *version, *build) : *version;
}

std::string machine() {
  const std::string model = os::sysctl_text("hw.model").value_or("unknown model");
  const std::string cpu = os::sysctl_text("machdep.cpu.brand_string").value_or("unknown CPU");
  const auto memory = os::sysctl_number("hw.memsize");
  const std::string memory_text =
      memory ? std::format("{} GiB", *memory >> 30) : std::string("unknown memory");
  const auto performance = os::sysctl_number("hw.perflevel0.physicalcpu");
  const auto efficiency = os::sysctl_number("hw.perflevel1.physicalcpu");
  const std::string cores =
      performance && efficiency
          ? std::format(", {} performance + {} efficiency cores", *performance, *efficiency)
          : std::string();
  return std::format("{}, {}, {} RAM{}", model, cpu, memory_text, cores);
}

std::vector<Found> find_tools(std::string_view macos) {
  return detect(reference_specs(), kFixedSearchPath, macos);
}

Build identify_build(const std::filesystem::path& program) {
  const std::string text = version_text(program);
  const auto end = text.find_last_not_of(" \t\r\n");
  return {program, end == std::string::npos ? std::string() : text.substr(0, end + 1)};
}

std::expected<Result, std::string> run(const Config& config) {
  if (!config.mode.cold && config.mode.runs == 0) {
    return std::unexpected("--runs must be at least 1");
  }
  if (config.builds.empty()) return std::unexpected("missing maior build");
  const std::string macos = macos_version();
  auto tools = maior_tools(config);
  std::vector<Skipped> skipped;
  for (Found& found : find_tools(macos)) {
    if (auto* tool = std::get_if<Tool>(&found)) {
      tools.push_back(std::move(*tool));
    } else {
      skipped.push_back(std::get<Skipped>(std::move(found)));
    }
  }
  if (config.only_tool) {
    const std::string& only = *config.only_tool;
    for (const Skipped& tool : skipped) {
      if (tool.name == only) {
        return std::unexpected(std::format("tool {} is skipped: {}", only, tool.reason));
      }
    }
    std::erase_if(tools, [&](const Tool& tool) { return kind_of(tool) != only; });
    if (tools.empty()) return std::unexpected(std::format("unknown tool {}", only));
    skipped.clear();
  }

  const auto start = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::size_t rounds = 1;
  if (!config.mode.cold) {
    for (const Tool& tool : tools) {
      std::print(stderr, "{}: warm-up run\n", tool.name);
      if (auto sample = run_once(tool, config.path); !sample) {
        return std::unexpected(sample.error());
      }
    }
    rounds = config.mode.runs;
  }
  std::vector<Row> rows;
  for (const Tool& tool : tools) {
    rows.push_back({tool.name, tool.version, tool.command_line(config.path), {}});
  }
  for (std::size_t round = 1; round <= rounds; ++round) {
    for (std::size_t k = 0; k < tools.size(); ++k) {
      // Every second round in reverse order, so no tool always runs right after the same one.
      const std::size_t i = round % 2 == 1 ? k : tools.size() - 1 - k;
      auto sample = run_once(tools[i], config.path);
      if (!sample) return std::unexpected(sample.error());
      print_progress(tools[i], round, rounds, *sample);
      rows[i].samples.push_back(*sample);
    }
  }

  const auto counts = maior_counts(config);
  if (!counts) return std::unexpected(counts.error());
  const std::string threads =
      config.threads ? std::to_string(*config.threads)
                     : std::format("default ({} = number of performance cores, at most {})",
                                   default_threads(), kMaxDefaultThreads);
  return Result{
      .report =
          Report{
              .date = local_time("%Y-%m-%d %H:%M:%S %Z", start),
              .path = config.path.string(),
              .mode = config.mode,
              .files = counts->files,
              .dirs = counts->dirs,
              .maior_errors = counts->errors,
              .commit = config.commit,
              .maior_threads = threads,
              .machine = machine(),
              .macos = macos,
              .rows = std::move(rows),
              .skipped = std::move(skipped),
              .runner_access = std::nullopt,
          },
      .stem = local_time("%Y-%m-%d-%H%M%S", start),
  };
}

}  // namespace maior::bench
