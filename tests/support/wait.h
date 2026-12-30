#pragma once

#include <algorithm>
#include <chrono>
#include <thread>

namespace maior::test {

// Polls until the condition holds; false when the time is up. Only for a state that gives no
// event to wait on (a file another process writes, a process that ends). The default limit is
// long, so a loaded machine does not fail the test; a passing test waits only as long as needed.
template <class Condition>
[[nodiscard]] bool wait_until(Condition&& condition,
                              std::chrono::milliseconds limit = std::chrono::seconds(30)) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  std::chrono::milliseconds pause(1);
  while (!condition()) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(pause);
    pause = std::min(pause * 2, std::chrono::milliseconds(20));
  }
  return true;
}

}  // namespace maior::test
