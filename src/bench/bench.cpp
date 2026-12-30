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

void add_maior_tools(std::vector<Tool>& tools, const MaiorCommand& maior,
                     std::optional<std::size_t> threads) {
  std::vector<std::string> common;
  if (threads) common = {"--threads", std::to_string(*threads)};
  std::vector<std::string> files = common;
  files.insert(files.end(), {"--files", "10"});
  const std::string build = maior.label.empty() ? "" : "@" + maior.label;
  tools.push_back(Tool{"maior" + build, maior.program, maior.prefix, common, maior.version});
  tools.push_back(Tool{"maior-files" + build, maior.program, maior.prefix, files,
                       maior.version + " (file mode)"});
}

// "maior@A" is a maior tool.
std::string_view kind_of(const Tool& tool) {
  return std::string_view(tool.name).substr(0, tool.name.find('@'));
}

std::uint64_t count_at(const JsonValue& value, std::string_view object, std::string_view key) {
  const JsonValue* parent = object.empty() ? &value : value.find(object);
  const JsonValue* field = parent != nullptr ? parent->find(key) : nullptr;
  const JsonNumber* number = field != nullptr ? field->number() : nullptr;
  return number != nullptr ? number->count.value_or(0) : 0;
}

// Called after the timed runs so this extra scan can't warm the cache for them.
std::expected<Counts, std::string> maior_counts(const MaiorCommand& maior,
                                                const std::filesystem::path& path,
                                                std::optional<std::size_t> threads) {
  std::vector<std::string> argv{maior.program.string()};
  argv.insert(argv.end(), maior.prefix.begin(), maior.prefix.end());
  argv.insert(argv.end(), {path.string(), "--json"});
  if (threads) argv.insert(argv.end(), {"--threads", std::to_string(*threads)});
  const auto output = os::run_command(argv, os::Output::inherit);
  if (!output) return std::unexpected("cannot run maior: " + cli::error_message(output.error()));
  if (output->status.code != 0) {
    return std::unexpected(
        std::format("maior scan failed: exit code {}", output->status.code.value_or(-1)));
  }
  const auto json = parse_json(output->text);
  if (!json) return std::unexpected("bad maior JSON: " + json.error());
  return Counts{
      .files = count_at(*json, "root", "files"),
      .dirs = count_at(*json, "root", "dirs"),
      .errors = count_at(*json, "", "error_count"),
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

std::vector<Found> find_tools(std::string_view search_path, std::string_view macos) {
  return detect(reference_specs(), search_path, macos);
}

std::string maior_version(const std::filesystem::path& program) {
  const std::string text = version_text(program);
  const auto end = text.find_last_not_of(" \t\r\n");
  return end == std::string::npos ? std::string() : text.substr(0, end + 1);
}

std::expected<Result, std::string> run(const Config& config) {
  if (!config.mode.cold && config.mode.runs == 0) {
    return std::unexpected("--runs must be at least 1");
  }
  const std::string macos = macos_version();
  std::vector<Tool> tools;
  add_maior_tools(tools, config.maior, config.threads);
  for (const MaiorCommand& build : config.other_builds) {
    add_maior_tools(tools, build, config.threads);
  }
  std::vector<Skipped> skipped;
  for (Found& found : find_tools(config.search_path, macos)) {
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

  const auto counts = maior_counts(config.maior, config.path, config.threads);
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
