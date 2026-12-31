#pragma once

#include <chrono>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "util/fd.h"
#include "util/function_ref.h"

namespace maior::ssh {

inline constexpr std::chrono::milliseconds kStopWait{5000};
inline constexpr std::chrono::milliseconds kKillWait{2000};

enum class Connection { terminal, tunnel, stream, install };

// Append only client options. The caller supplies any forwarding endpoint, host and command.
void append_options(std::vector<std::string>& argv, Connection use);

// Dialog replies and closing the SSH child's stdin must never race.
class InputPipe {
 public:
  explicit InputPipe(Fd fd = Fd{}) : fd_(std::move(fd)) {}
  void set(Fd fd);
  void write_line(std::string_view line);
  void close() { set(Fd{}); }

 private:
  std::mutex mutex_;
  Fd fd_;
};

// After closing stdin, wait for the SSH process itself. Pipe EOF is independent of exit.
// The caller still owns the child and collects its exit status.
void stop_child(int pid, std::chrono::milliseconds grace, std::chrono::milliseconds after_term,
                FunctionRef<bool(std::chrono::milliseconds)> exited);

// A descendant may keep the pipe open after SSH exits. Do not deliver a partial line on stop.
void read_lines(const Fd& output, std::stop_token stop, FunctionRef<void(std::string_view)> line);

}  // namespace maior::ssh
