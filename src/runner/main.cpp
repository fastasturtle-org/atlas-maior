#include <cstdio>
#include <exception>
#include <print>
#include <string_view>
#include <vector>

#include "runner/paths.h"
#include "runner/serve.h"
#include "scan/os.h"
#include "util/arg_reader.h"

#ifndef MAIOR_COMMIT
#define MAIOR_COMMIT "unknown (not built by install-runner)"
#endif

namespace maior::runner {
namespace {

// launchd starts it with no arguments; --state-dir and --home are for tests.
int run_main(std::span<const std::string_view> argv) {
  std::optional<std::filesystem::path> state_dir;
  std::optional<std::filesystem::path> home = home_dir();
  ArgReader reader(argv);
  while (!reader.done()) {
    const std::string_view arg = reader.next();
    const auto value = arg == "--state-dir" || arg == "--home" ? reader.value() : std::nullopt;
    if (!value) {
      std::print(stderr, "maior-runner: unknown or incomplete argument '{}'\n", arg);
      return 1;
    }
    (arg == "--state-dir" ? state_dir : home) = std::filesystem::path(*value);
  }
  if (!home) {
    std::print(stderr, "maior-runner: HOME is not set\n");
    return 1;
  }
  // The measured maior sits next to the runner in the bundle.
  const auto self = os::executable_path();
  const Context context{
      .state_dir = state_dir.value_or(Paths::for_home(*home).state_dir),
      .home = *home,
      .maior_bin = self ? self->parent_path() / "maior" : std::filesystem::path("maior"),
      .commit = MAIOR_COMMIT,
  };
  const auto response = serve(context);
  if (!response) {
    std::print(stderr, "maior-runner: {}\n", response.error());
    return 1;
  }
  const std::string access =
      response->full_disk_access ? (*response->full_disk_access ? "yes" : "no") : "unknown";
  std::print(stderr, "maior-runner {}: op {}, ok {}, full disk access {}\n",
             response->runner_version, response->op.value_or("none"), response->ok, access);
  return response->ok ? 0 : 1;
}

}  // namespace
}  // namespace maior::runner

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  try {
    return maior::runner::run_main(args);
  } catch (const std::exception& error) {
    std::print(stderr, "maior-runner: {}\n", error.what());
    return 1;
  }
}
