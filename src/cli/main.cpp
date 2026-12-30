#include <array>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "cli/args.h"
#include "cli/report.h"
#include "cli/runner_command.h"
#include "cli/serve_command.h"
#include "cli/session_command.h"
#include "cli/ssh.h"
#include "cli/summary.h"
#include "scan/cross.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "scan/timing.h"
#include "util/utf8.h"

#if defined(_WIN32)
#include "maior_reader_sha256.h"
#include "scan/windows_mft.h"
#endif

namespace maior::cli {
namespace {

// Argument and exception messages can contain a private path even before a scan starts.
bool diagnostic_request(std::span<const std::string_view> args) {
  if (args.empty() || args.front() != "scan") return false;
  for (auto arg : args.subspan(1)) {
    if (arg == "--") break;
    if (arg == "--diagnostics" || arg.starts_with("--diagnostics=")) return true;
  }
  return false;
}

int diagnostic_error(int code) {
  std::print("{{\"error\":\"{}\"}}\n", code == 2 ? "usage" : "scan_failed");
  return code;
}

int run_scan(const ScanArgs& args) {
  const CrossPlan plan = plan_crossings(args.path, args.cross);
  ScanDiagnostics stages;
  const ScanOptions options{
      .threads = args.threads,
      .file_mode = args.files.has_value(),
      .cross = &plan,
      .reader = args.reader.value_or(ScanReader::walk),
      .diagnostics = args.diagnostics ? &stages : nullptr,
      .no_mft_timeout = args.no_mft_timeout,
  };
  if (args.diagnostics) {
    const Timer timer;
    const auto result = scan(args.path, options);
    const auto elapsed = timer.elapsed();
    if (!result) return diagnostic_error(1);
    const auto usage = os::self_usage();
    std::print("{}\n", format_diagnostics(options, *result, elapsed,
                                          usage ? std::optional{usage->max_rss} : std::nullopt));
    return 0;
  }
  for (const std::string& warning : plan.warnings) std::print(stderr, "maior: {}\n", warning);
  auto summary = scan_summary(args.path, options, args.files);
  if (!summary) {
    std::print(stderr, "maior: cannot scan {}: {}\n", to_utf8_lossy(args.path),
               error_message(summary.error()));
    return 1;
  }
  if (args.reader) {
    if (!summary->reader) summary->reader = ScanReader::walk;
    if (!args.json && !summary->fallback.empty())
      std::print(stderr, "maior: using a regular scan ({})\n", summary->fallback);
  }
  if (args.json) {
    std::print("{}\n", format_json(*summary));
  } else {
    std::print("{}", format_text(*summary));
  }
  return 0;
}

int run_main(std::span<const std::string_view> args) {
  const auto session = [](std::string_view name) {
    return name == "open" || name == "status" || name == "set";
  };
  if ((!args.empty() && session(args.front())) ||
      (args.size() == 2 && args.front() == "help" && session(args[1]))) {
    return run_session_command(args);
  }
  if (!os::kFeatures.runner && !args.empty() && args.front() == "runner") {
    std::print(stderr, "maior: the runner is macOS only; on {} run maior scan or serve\n",
               os::system_name());
    return 2;
  }
  if (!args.empty() && args.front() == "runner") return run_runner_command(args.subspan(1));
  if (args.size() == 2 && args.front() == "help" && args[1] == "runner") {
    return run_runner_command(std::array<std::string_view, 1>{"--help"});
  }
  const auto command = parse_command_line(args);
  if (!command) {
    if (diagnostic_request(args)) return diagnostic_error(2);
    std::print(stderr, "maior: {}\n\n{}", command.error().message, command.error().usage);
    return 2;
  }
  if (const auto* message = std::get_if<Message>(&*command)) {
    std::print("{}", message->text);
    return 0;
  }
  if (const auto* ssh = std::get_if<SshArgs>(&*command)) return run_ssh(*ssh);
  const auto* serve = std::get_if<ServeArgs>(&*command);
  const auto& path = serve ? serve->path : std::get<ScanArgs>(*command).path;
  if (path.size() == 2 && path[1] == ':' && std::filesystem::path(path).has_root_name() &&
      (serve || !std::get<ScanArgs>(*command).diagnostics)) {
    std::print(
        stderr,
        "maior: '{}' means the current folder on that drive. Use '{}/' for the whole drive.\n",
        path, path);
  }
  if (serve) return run_serve(*serve);
  return run_scan(std::get<ScanArgs>(*command));
}

}  // namespace
}  // namespace maior::cli

int main(int argc, char** argv) {
#if defined(_WIN32)
  maior::os::win::expect_ntfs_reader(kReaderSha256);
#endif
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  try {
    return maior::cli::run_main(args);
  } catch (const std::exception& error) {
    if (maior::cli::diagnostic_request(args)) return maior::cli::diagnostic_error(1);
    // Such as std::bad_alloc from a scan: a message, not an abort.
    std::print(stderr, "maior: {}\n", error.what());
    return 1;
  }
}
