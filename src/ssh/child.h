#pragma once

#include <chrono>
#include <stop_token>
#include <string_view>

#include "util/fd.h"
#include "util/function_ref.h"

namespace maior::ssh {

inline constexpr std::chrono::milliseconds kStopWait{5000};
inline constexpr std::chrono::milliseconds kKillWait{2000};

// After closing stdin, wait for the SSH process itself. Pipe EOF is independent of exit.
// The caller still owns the child and collects its exit status.
void stop_child(int pid, std::chrono::milliseconds grace, std::chrono::milliseconds after_term,
                FunctionRef<bool(std::chrono::milliseconds)> exited);

// A descendant may keep the pipe open after SSH exits. Do not deliver a partial line on stop.
void read_lines(const Fd& output, std::stop_token stop, FunctionRef<void(std::string_view)> line);

}  // namespace maior::ssh
