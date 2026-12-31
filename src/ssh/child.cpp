#include "ssh/child.h"

#include <array>
#include <string>

#include "scan/os.h"

namespace maior::ssh {

void stop_child(int pid, std::chrono::milliseconds grace, std::chrono::milliseconds after_term,
                FunctionRef<bool(std::chrono::milliseconds)> exited) {
  if (exited(grace)) return;
  (void)os::terminate(pid);
  if (!exited(after_term)) (void)os::kill_process(pid);
}

void read_lines(const Fd& output, std::stop_token stop, FunctionRef<void(std::string_view)> line) {
  // A question line is far below this limit. Discard longer lines as a whole.
  constexpr std::size_t kMaxLine = 1024 * 1024;
  std::string pending;
  bool skipping = false;
  std::array<char, 4096> chunk{};
  while (!stop.stop_requested()) {
    const auto count = os::read_some(output, chunk, stop);
    if (!count || *count == 0) break;
    std::string_view rest(chunk.data(), *count);
    while (!rest.empty() && !stop.stop_requested()) {
      const auto end = rest.find('\n');
      const auto part = rest.substr(0, end);
      if (pending.size() + part.size() > kMaxLine) skipping = true;
      if (!skipping) pending += part;
      if (end == rest.npos) break;
      if (!skipping) line(pending);
      pending.clear();
      skipping = false;
      rest.remove_prefix(end + 1);
    }
  }
  if (!pending.empty() && !skipping && !stop.stop_requested()) line(pending);
}

}  // namespace maior::ssh
