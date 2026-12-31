#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

#include "scan/posix.h"

#if defined(__APPLE__)
#include <crt_externs.h>
#else
extern char** environ;
#endif

namespace maior::os {
namespace {

std::uint64_t to_micros(const timeval& t) {
  return static_cast<std::uint64_t>(std::max<time_t>(t.tv_sec, 0)) * 1'000'000 +
         static_cast<std::uint64_t>(std::max<suseconds_t>(t.tv_usec, 0));
}

std::uint64_t rss_bytes(const rusage& usage) {
  const auto rss = static_cast<std::uint64_t>(std::max<long>(usage.ru_maxrss, 0));
#if defined(__APPLE__)
  return rss;
#else
  return rss * 1024;  // Linux reports KiB.
#endif
}

class SpawnSetup {
 public:
  SpawnSetup() {
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawnattr_init(&attributes);
  }
  ~SpawnSetup() {
    ::posix_spawn_file_actions_destroy(&actions);
    ::posix_spawnattr_destroy(&attributes);
  }
  SpawnSetup(const SpawnSetup&) = delete;
  SpawnSetup& operator=(const SpawnSetup&) = delete;

  posix_spawn_file_actions_t actions{};
  posix_spawnattr_t attributes{};
};

std::expected<std::pair<Fd, Fd>, std::error_code> make_pipe() {
  std::array<int, 2> ends{};
#if defined(__APPLE__)
  if (::pipe(ends.data()) != 0) return std::unexpected(last_error());
#else
  if (::pipe2(ends.data(), O_CLOEXEC) != 0) return std::unexpected(last_error());
#endif
  return std::pair(Fd(ends[0]), Fd(ends[1]));
}

}  // namespace

std::expected<Usage, std::error_code> self_usage() {
  rusage usage{};
  if (::getrusage(RUSAGE_SELF, &usage) != 0) return std::unexpected(last_error());
  return Usage{
      .user_us = to_micros(usage.ru_utime),
      .system_us = to_micros(usage.ru_stime),
      .max_rss = rss_bytes(usage),
  };
}

// Each directory with queued children keeps a descriptor open for openat.
void raise_open_files_limit() {
#if defined(__APPLE__)
  constexpr rlim_t wanted = OPEN_MAX;  // macOS rejects values above OPEN_MAX.
#else
  constexpr rlim_t wanted = 65'536;
#endif
  rlimit limit{};
  if (::getrlimit(RLIMIT_NOFILE, &limit) != 0) return;
  const auto target = std::min(wanted, limit.rlim_max);
  if (limit.rlim_cur >= target) return;
  limit.rlim_cur = target;
  ::setrlimit(RLIMIT_NOFILE, &limit);
}

std::expected<Child, std::error_code> spawn(std::span<const std::string> argv, Output out,
                                            Output err, Input in) {
  if (argv.empty()) return std::unexpected(errno_code(EINVAL));
  std::vector<char*> args;
  for (const std::string& arg : argv) args.push_back(const_cast<char*>(arg.c_str()));
  args.push_back(nullptr);

  std::pair<Fd, Fd> output;
  if (out == Output::capture || err == Output::capture) {
    auto made = make_pipe();
    if (!made) return std::unexpected(made.error());
    output = std::move(*made);
  }
  std::pair<Fd, Fd> input;
  if (in == Input::pipe) {
    auto made = make_pipe();
    if (!made) return std::unexpected(made.error());
    input = std::move(*made);
  }
  SpawnSetup setup;
  // The child gets the default action for each signal, even one we ignore or catch.
  sigset_t all{};
  sigset_t none{};
  sigfillset(&all);
  sigemptyset(&none);
  ::posix_spawnattr_setsigdefault(&setup.attributes, &all);
  ::posix_spawnattr_setsigmask(&setup.attributes, &none);
  short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
  if (in == Input::detached) flags |= POSIX_SPAWN_SETPGROUP;
#if defined(__APPLE__)
  flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
  ::posix_spawnattr_setflags(&setup.attributes, flags);
  if (in == Input::pipe) {
    ::posix_spawn_file_actions_adddup2(&setup.actions, input.first.get(), STDIN_FILENO);
  } else {
    ::posix_spawn_file_actions_addopen(&setup.actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  }
  for (const auto& [target, mode] :
       {std::pair(STDOUT_FILENO, out), std::pair(STDERR_FILENO, err)}) {
    switch (mode) {
      case Output::discard:
        ::posix_spawn_file_actions_addopen(&setup.actions, target, "/dev/null", O_WRONLY, 0);
        break;
      case Output::inherit:
#if defined(__APPLE__)
        ::posix_spawn_file_actions_addinherit_np(&setup.actions, target);
#endif
        break;
      case Output::capture:
        ::posix_spawn_file_actions_adddup2(&setup.actions, output.second.get(), target);
        break;
    }
  }
#if defined(__APPLE__)
  char** env = *::_NSGetEnviron();
#else
  // No other descriptor of ours leaks in, even one without O_CLOEXEC.
  ::posix_spawn_file_actions_addclosefrom_np(&setup.actions, STDERR_FILENO + 1);
  char** env = environ;
#endif
  pid_t pid = 0;
  const int result =
      ::posix_spawnp(&pid, args[0], &setup.actions, &setup.attributes, args.data(), env);
  if (result != 0) return std::unexpected(errno_code(result));
  return Child{.pid = pid, .output = std::move(output.first), .input = std::move(input.second)};
}

std::expected<ExitStatus, std::error_code> wait_child(int pid) {
  int status = 0;
  rusage usage{};
  const auto result = retry_eintr([&] { return ::wait4(pid, &status, 0, &usage); });
  if (!result) return std::unexpected(result.error());
  return ExitStatus{
      .code = WIFEXITED(status) ? std::optional(WEXITSTATUS(status)) : std::nullopt,
      .max_rss = rss_bytes(usage),
      .user_us = to_micros(usage.ru_utime),
      .system_us = to_micros(usage.ru_stime),
  };
}

}  // namespace maior::os
