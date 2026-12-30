#include "runner/client.h"

#include <cstdlib>
#include <format>
#include <thread>
#include <vector>

#include "cli/summary.h"
#include "runner/lock.h"
#include "scan/os.h"

namespace maior::runner {
namespace {

constexpr auto kPendingRequestAge = std::chrono::seconds(30);
constexpr auto kPollInterval = std::chrono::milliseconds(50);
constexpr std::string_view kInstallHint =
    "Install it with `scripts/install-runner.sh` in the source folder of Atlas Maior; the steps "
    "are in docs/runner.md.";

class PendingRequest {
 public:
  explicit PendingRequest(std::filesystem::path path) : path_(std::move(path)) {}
  PendingRequest(const PendingRequest&) = delete;
  PendingRequest& operator=(const PendingRequest&) = delete;
  ~PendingRequest() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }

 private:
  std::filesystem::path path_;
};

std::expected<void, std::string> check_installed(const Paths& paths) {
  for (const auto& path : {paths.executable(), paths.plist()}) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
      return std::unexpected(std::format("the runner is not installed ({} is missing). {}",
                                         path.string(), kInstallHint));
    }
  }
  return {};
}

std::expected<void, std::string> check_idle(const std::filesystem::path& state_dir) {
  if (const auto pid = lock_holder(state_dir); pid && os::process_alive(*pid)) {
    return std::unexpected(busy_message(*pid));
  }
  const auto request = state_dir / kRequestFile;
  std::error_code error;
  const auto written = std::filesystem::last_write_time(request, error);
  if (error) return {};
  if (std::filesystem::file_time_type::clock::now() - written < kPendingRequestAge) {
    return std::unexpected("the runner is busy: another request is waiting to start");
  }
  // Stale: no runner took it.
  std::filesystem::remove(request, error);
  return {};
}

std::string status_text(const os::ExitStatus& status) {
  return status.code ? std::format("exit code {}", *status.code) : "killed by a signal";
}

std::expected<void, std::string> start(const Launcher& launcher) {
  std::vector<std::string> argv;
  if (launcher.program) {
    argv = {launcher.program->string()};
  } else {
    argv = {"/bin/launchctl", "kickstart", std::format("gui/{}/{}", os::user_id(), kBundleId)};
  }
  std::string shown;
  for (const std::string& arg : argv) shown += (shown.empty() ? "" : " ") + arg;
  const auto output = os::run_command(argv, os::Output::capture);
  if (!output) {
    return std::unexpected(
        std::format("cannot run {}: {}", shown, cli::error_message(output.error())));
  }
  if (output->status.code == 0) return {};
  const auto end = output->text.find_last_not_of(" \n");
  const std::string message = end == std::string::npos ? "" : output->text.substr(0, end + 1);
  return std::unexpected(
      std::format("the runner did not start: `{}` failed ({}): {}. Is the job loaded? Run "
                  "`scripts/install-runner.sh` again (see docs/runner.md).",
                  shown, status_text(output->status), message));
}

}  // namespace

Launcher Launcher::from_env() {
  const char* program = std::getenv(kLauncherVariable.data());
  if (program == nullptr || *program == '\0') return {};
  return Launcher{.program = std::filesystem::path(program)};
}

std::expected<Paths, std::string> paths_from_env() {
  const auto home = home_dir();
  if (!home) return std::unexpected("HOME is not set");
  return Paths::for_home(*home);
}

std::expected<Response, std::string> call(const Paths& paths, const Launcher& launcher,
                                          const Request& request, std::chrono::milliseconds limit) {
  if (auto installed = check_installed(paths); !installed) {
    return std::unexpected(installed.error());
  }
  const auto& state = paths.state_dir;
  if (auto prepared = prepare_state_dir(state); !prepared) {
    return std::unexpected(prepared.error());
  }
  std::error_code error;
  if (auto idle = check_idle(state); !idle) return std::unexpected(idle.error());

  // Claim the slot (O_EXCL) before clearing the old result. The other way round, a client that
  // slips in between would lose its result.
  const auto request_path = state / kRequestFile;
  if (auto written = os::write_new_file(request_path, request_json(request), kStateFileMode);
      !written) {
    if (written.error() == std::errc::file_exists) {
      return std::unexpected("the runner is busy: another request is waiting to start");
    }
    return std::unexpected("cannot write the request: " + cli::error_message(written.error()));
  }
  const PendingRequest pending(request_path);
  const auto result_path = state / kResultFile;
  std::filesystem::remove(result_path, error);

  if (auto started = start(launcher); !started) {
    // A foreground launcher (tests) exits non-zero when the request fails, but the result is
    // there.
    if (!std::filesystem::exists(result_path, error)) return std::unexpected(started.error());
  }
  const auto begin = std::chrono::steady_clock::now();
  while (true) {
    if (const auto text = read_state_file(result_path)) {
      auto response = parse_response(*text);
      if (!response) return std::unexpected("cannot read the result: " + response.error());
      return response;
    }
    if (std::chrono::steady_clock::now() - begin >= limit) {
      return std::unexpected(
          std::format("the runner did not finish in {:g} s (the time limit); see the log in "
                      "~/.local/state/maior/runner/{}",
                      std::chrono::duration<double>(limit).count(), kLogFile));
    }
    std::this_thread::sleep_for(kPollInterval);
  }
}

}  // namespace maior::runner
