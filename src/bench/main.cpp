#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include "bench/bench.h"
#include "cli/summary.h"
#include "runner/bench_report.h"
#include "runner/client.h"
#include "scan/os.h"
#include "util/arg_reader.h"

namespace maior::bench {
namespace {

constexpr std::string_view kUsage =
    "Measure maior and other disk usage tools on one directory tree.\n"
    "\n"
    "Usage: maior-bench <PATH> [OPTIONS]\n"
    "       maior-bench --list-tools\n"
    "\n"
    "Options:\n"
    "      --runs <N>       Measured rounds after one warm-up run of each tool [default: 5]\n"
    "      --cold           One measured run of one tool, no warm-up (needs --tool); clear the\n"
    "                       file cache before\n"
    "      --tool <NAME>    Run only this tool: maior, maior-files, du, gdu, dua or pdu\n"
    "      --threads <N>    Worker threads of maior\n"
    "      --maior <FILE>   Measure this maior build, not the one next to maior-bench.\n"
    "                       Given more than once: the builds run in the same rounds, as\n"
    "                       maior@A, maior@B, ...\n"
    "      --out-dir <DIR>  Directory for the report [default: bench/results]\n"
    "      --runner         Let the signed runner do the run, with its Full Disk Access\n"
    "      --timeout <S>    Time limit for --runner in seconds [default: 21600]\n"
    "      --list-tools     Print which tools are present and exit\n"
    "  -h, --help           Print help\n";

struct Args {
  std::optional<std::filesystem::path> path;
  Mode mode{.cold = false, .runs = 5};
  std::optional<std::string> tool;
  std::optional<std::size_t> threads;
  std::vector<std::filesystem::path> builds;
  std::filesystem::path out_dir = "bench/results";
  bool list_tools = false;
  bool runner = false;
  std::chrono::seconds limit = std::chrono::hours(6);
  bool help = false;
};

std::expected<Args, std::string> parse_args(std::span<const std::string_view> argv) {
  Args args;
  ArgReader reader(argv);
  while (!reader.done()) {
    const std::string_view arg = reader.next();
    if (arg == "-h" || arg == "--help") {
      args.help = true;
    } else if (bool* flag = arg == "--cold"         ? &args.mode.cold
                            : arg == "--list-tools" ? &args.list_tools
                            : arg == "--runner"     ? &args.runner
                                                    : nullptr) {
      if (reader.has_inline_value()) {
        return std::unexpected(std::format("'{}' takes no value", arg));
      }
      *flag = true;
    } else if (arg == "--runs" || arg == "--threads" || arg == "--timeout") {
      const auto count = reader.count();
      if (!count) return std::unexpected(std::format("'{}' needs a number", arg));
      if (arg == "--runs") args.mode.runs = *count;
      if (arg == "--threads") args.threads = *count;
      if (arg == "--timeout") args.limit = std::chrono::seconds(*count);
    } else if (arg == "--tool" || arg == "--out-dir" || arg == "--maior") {
      const auto value = reader.value();
      if (!value) return std::unexpected(std::format("'{}' needs a value", arg));
      if (arg == "--tool") {
        args.tool = std::string(*value);
      } else if (arg == "--maior") {
        args.builds.push_back(std::filesystem::absolute(*value).lexically_normal());
      } else {
        args.out_dir = *value;
      }
    } else if (arg.starts_with('-')) {
      return std::unexpected(std::format("unknown option '{}'", arg));
    } else if (args.path) {
      return std::unexpected(std::format("unexpected argument '{}'", arg));
    } else {
      args.path = std::filesystem::path(arg);
    }
  }
  if (args.help || args.list_tools) return args;
  if (!args.path) return std::unexpected("missing <PATH>");
  if (args.mode.cold && !args.tool) return std::unexpected("--cold needs --tool");
  if (args.mode.runs == 0) return std::unexpected("--runs must be at least 1");
  if (args.runner && !args.builds.empty()) {
    return std::unexpected("--maior cannot be used with --runner");
  }
  if (args.builds.size() > 26) return std::unexpected("at most 26 builds");
  if (args.mode.cold && args.builds.size() > 1) {
    return std::unexpected("--cold measures one build");
  }
  return args;
}

std::string git_text(std::vector<std::string> argv) {
  argv.insert(argv.begin(), "git");
  const auto output = os::run_command(argv, os::Output::discard);
  if (!output || output->status.code != 0) return {};
  const auto end = output->text.find_last_not_of(" \n");
  return end == std::string::npos ? std::string() : output->text.substr(0, end + 1);
}

std::string commit() {
  const std::string head = git_text({"rev-parse", "--short", "HEAD"});
  if (head.empty()) return "unknown";
  const bool dirty = !git_text({"status", "--porcelain", "--untracked-files=no"}).empty();
  return dirty ? head + " + uncommitted changes" : head;
}

void list_tools() {
  std::print("maior present  (built from this repository)\n");
  for (const Found& found : find_tools(kFixedSearchPath, macos_version())) {
    if (const auto* tool = std::get_if<Tool>(&found)) {
      std::print("{:<6} present  {}  ({})\n", tool->name, tool->program.string(), tool->version);
    } else {
      const auto& skipped = std::get<Skipped>(found);
      std::print("{:<6} skipped  {}\n", skipped.name, skipped.reason);
    }
  }
}

int run_through_runner(const Args& args, const std::filesystem::path& path) {
  const auto paths = runner::paths_from_env();
  if (!paths) {
    std::print(stderr, "maior-bench: {}\n", paths.error());
    return 1;
  }
  const runner::BenchRequest request{.path = path,
                                     .runs = args.mode.runs,
                                     .cold = args.mode.cold,
                                     .tool = args.tool,
                                     .threads = args.threads};
  std::print(stderr, "Running the benchmark through the runner...\n");
  const auto response = runner::call(*paths, runner::Launcher::from_env(), request, args.limit);
  if (!response) {
    std::print(stderr, "maior-bench: {}\n", response.error());
    return 1;
  }
  const auto saved = runner::save_runner_report(*response, args.out_dir);
  if (!saved) {
    std::print(stderr, "maior-bench: {}\n", saved.error());
    return 1;
  }
  std::print("{}\nReport: {}\n", saved->text, saved->file.string());
  if (const std::string here = commit(); response->runner_commit != here) {
    std::print(stderr,
               "Note: the runner was built from {}; this repository is at {}. Run "
               "scripts/install-runner.sh to measure the current code.\n",
               response->runner_commit, here);
  }
  return 0;
}

int run_main(std::span<const std::string_view> argv) {
  const auto args = parse_args(argv);
  if (!args) {
    std::print(stderr, "maior-bench: {}\n\n{}", args.error(), kUsage);
    return 2;
  }
  if (args->help) {
    std::print("{}", kUsage);
    return 0;
  }
  if (args->list_tools) {
    list_tools();
    return 0;
  }

  const auto self = os::executable_path();
  if (!self) {
    std::print(stderr, "maior-bench: cannot find its own path: {}\n",
               cli::error_message(self.error()));
    return 1;
  }
  std::error_code error;
  const auto path = std::filesystem::canonical(*args->path, error);
  if (error) {
    std::print(stderr, "maior-bench: cannot use {}: {}\n", args->path->string(),
               cli::error_message(error));
    return 1;
  }
  if (args->runner) return run_through_runner(*args, path);
  std::vector<MaiorCommand> builds;
  for (const std::filesystem::path& program : args->builds) {
    builds.push_back({.program = program, .version = maior_version(program)});
  }
  if (builds.size() > 1) {
    for (std::size_t i = 0; i < builds.size(); ++i)
      builds[i].label = std::string(1, static_cast<char>('A' + i));
  }
  if (builds.empty()) {
    const auto maior = self->parent_path() / "maior";
    builds.push_back({.program = maior, .version = maior_version(maior)});
  }
  const Config config{
      .path = path,
      .mode = args->mode,
      .only_tool = args->tool,
      .maior = builds.front(),
      .other_builds = {builds.begin() + 1, builds.end()},
      .threads = args->threads,
      .commit = commit(),
  };
  const auto result = run(config);
  if (!result) {
    std::print(stderr, "maior-bench: {}\n", result.error());
    return 1;
  }
  const std::string text = result->report.render();
  const auto file = write_new(args->out_dir, result->stem, text);
  if (!file) {
    std::print(stderr, "maior-bench: cannot write the report: {}\n",
               cli::error_message(file.error()));
    return 1;
  }
  std::print("{}\nReport: {}\n", text, file->string());
  return 0;
}

}  // namespace
}  // namespace maior::bench

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  return maior::bench::run_main(args);
}
