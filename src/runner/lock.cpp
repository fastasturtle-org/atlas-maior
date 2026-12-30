#include "runner/lock.h"

#include <charconv>
#include <format>

#include "cli/summary.h"
#include "runner/paths.h"
#include "scan/os.h"

namespace maior::runner {

std::string busy_message(int pid) {
  return std::format(
      "the runner is busy with another request (process {}); try again when it is done", pid);
}

std::optional<int> lock_holder(const std::filesystem::path& state_dir) {
  const auto text = read_state_file(state_dir / kLockFile);
  if (!text) return std::nullopt;
  const std::string& pid_text = *text;
  int pid = 0;
  const auto [end, error] =
      std::from_chars(pid_text.data(), pid_text.data() + pid_text.size(), pid);
  if (error != std::errc{} || end != pid_text.data() + pid_text.size()) return std::nullopt;
  return pid;
}

std::expected<Lock, std::string> Lock::acquire(const std::filesystem::path& state_dir, int pid) {
  const auto path = state_dir / kLockFile;
  // The retry is for after we've removed a stale lock.
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto written = os::write_new_file(path, std::to_string(pid), kStateFileMode);
    if (written) return Lock(path);
    if (written.error() != std::errc::file_exists) {
      return std::unexpected("cannot take the runner lock: " + cli::error_message(written.error()));
    }
    const auto holder = lock_holder(state_dir);
    if (holder && os::process_alive(*holder)) return std::unexpected(busy_message(*holder));
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
  }
  return std::unexpected("cannot take the runner lock: the lock file came back");
}

Lock::~Lock() {
  if (path_.empty()) return;
  std::error_code ignored;
  std::filesystem::remove(path_, ignored);
}

}  // namespace maior::runner
