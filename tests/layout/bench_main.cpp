#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "layout/bench_run.h"
#include "layout/stats.h"
#include "layout/tree_dump.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "server/scan_tree.h"
#include "support/synthetic_tree.h"

namespace maior::layout {
namespace {

constexpr std::string_view kUsage =
    "layout-bench: bytes per node and read times of tree layouts\n"
    "\n"
    "  layout-bench dump <folder> <file>      scan a folder as the server does; write a tree dump\n"
    "  layout-bench synth <nodes> <seed> <file>  write a dump of a synthetic tree\n"
    "  layout-bench stats <file>              what a compact layout can use in a dump (totals)\n"
    "  layout-bench list                      the candidates\n"
    "  layout-bench run [options] <input>...  measure; an input is a dump or synth:<nodes>:<seed>\n"
    "      --candidate <name>   only this one (repeat for more); baseline is always measured\n"
    "      --rounds <n>         interleaved rounds (default 5)\n"
    "      --seed <n>           picks the random folders and nodes (default 1)\n"
    "      --out <folder>       where the report goes (default bench/results/layout)\n"
    "      --cache <folder>     where synth inputs are kept as dumps (default: --out)\n"
    "      --no-build           skip the build measurements in child processes\n"
    "\n"
    "A dump is a benchmark input, not the snapshot format. It holds real names: it is written\n"
    "with mode 0600; keep it on this machine.\n";

constexpr UnixTime kSyntheticNow = 1'800'000'000;

int fail(const std::string& message) {
  std::fprintf(stderr, "layout-bench: %s\n", message.c_str());
  return 2;
}

int dump_folder(const std::filesystem::path& folder, const std::filesystem::path& file) {
  const auto started = std::chrono::system_clock::now().time_since_epoch();
  const UnixTime now =
      to_unix_time(std::chrono::duration_cast<std::chrono::seconds>(started).count());
  const UnixTime limit = add_seconds(now, kFutureSlack);
  auto result = scan(folder, ScanOptions{.file_mode = true, .memory = os::page_memory()});
  if (!result)
    return fail(std::format("cannot scan {}: {}", folder.string(), result.error().message()));
  const std::size_t errors = result->errors.size();
  Dump dump{.tree = server::tree_from_scan(std::move(*result), os::page_memory(), limit),
            .scan_time = now,
            .time_limit = limit};
  if (auto written = write_dump(file, dump); !written) return fail(written.error());
  std::printf("%zu nodes, %zu scan errors -> %s\n", dump.tree.size(), errors,
              file.string().c_str());
  return 0;
}

int dump_synthetic(std::uint32_t nodes, std::uint32_t seed, const std::filesystem::path& file) {
  const Dump dump{.tree = test::synthetic_tree(
                      {.seed = seed, .nodes = nodes, .now = kSyntheticNow, .projects = true}),
                  .scan_time = kSyntheticNow,
                  .time_limit = add_seconds(kSyntheticNow, kFutureSlack)};
  if (auto written = write_dump(file, dump); !written) return fail(written.error());
  std::printf("%zu nodes -> %s\n", dump.tree.size(), file.string().c_str());
  return 0;
}

int stats(const std::filesystem::path& file) {
  auto dump = read_dump(file);
  if (!dump) return fail(dump.error());
  std::fputs(tree_stats(dump->tree).c_str(), stdout);
  return 0;
}

int run_main(const std::filesystem::path& self, const std::vector<std::string_view>& args) {
  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    std::fputs(kUsage.data(), stdout);
    return args.empty() ? 2 : 0;
  }
  const std::string_view command = args[0];
  if (command == "dump" && args.size() == 3) return dump_folder(args[1], args[2]);
  if (command == "synth" && args.size() == 4) {
    return dump_synthetic(static_cast<std::uint32_t>(std::stoul(std::string(args[1]))),
                          static_cast<std::uint32_t>(std::stoul(std::string(args[2]))), args[3]);
  }
  if (command == "stats" && args.size() == 2) return stats(args[1]);
  if (command == "list") return list_candidates();
  if (command == "run") return run_bench(self, std::vector(args.begin() + 1, args.end()));
  if (command == "build-child") return build_child(std::vector(args.begin() + 1, args.end()));
  std::fputs(kUsage.data(), stderr);
  return 2;
}

}  // namespace
}  // namespace maior::layout

int main(int argc, char** argv) {
  try {
    return maior::layout::run_main(std::filesystem::canonical(argv[0]),
                                   std::vector<std::string_view>(argv + 1, argv + argc));
  } catch (const std::exception& error) {
    std::fprintf(stderr, "layout-bench: %s\n", error.what());
    return 1;
  }
}
