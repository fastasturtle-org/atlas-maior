#pragma once

#include <functional>
#include <stop_token>
#include <system_error>
#include <thread>
#include <utility>

namespace maior {

using WorkerTask = std::function<void(std::stop_token)>;
using WorkerLauncher = std::function<std::jthread(WorkerTask)>;

// Inject a launcher to exercise startup errors without exhausting OS resources.
// Callers can publish busy or ready only once a real thread owns the work.
[[nodiscard]] inline std::jthread start_worker(const WorkerLauncher& launch, WorkerTask work) {
  if (!launch) return std::jthread(std::move(work));
  auto thread = launch(std::move(work));
  if (!thread.joinable())
    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
  return thread;
}

}  // namespace maior
