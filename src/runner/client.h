#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "runner/paths.h"
#include "runner/protocol.h"

namespace maior::runner {

// Test hook: a program to start instead of `launchctl kickstart`.
inline constexpr std::string_view kLauncherVariable = "MAIOR_RUNNER_LAUNCHER";

struct Launcher {
  std::optional<std::filesystem::path> program;  // nullopt: launchctl kickstart

  [[nodiscard]] static Launcher from_env();
};

// Polls for result.json: kickstart returns right away, so there is no process to wait for.
[[nodiscard]] std::expected<Response, std::string> call(const Paths& paths,
                                                        const Launcher& launcher,
                                                        const Request& request,
                                                        std::chrono::milliseconds limit);

[[nodiscard]] std::expected<Paths, std::string> paths_from_env();

}  // namespace maior::runner
