#include "scan/thread_pool.h"

#include <algorithm>
#include <thread>
#include <utility>

#include "scan/os.h"

namespace maior {

ThreadPool::ThreadPool(std::size_t threads) : queues_(std::max<std::size_t>(threads, 1)) {}

void ThreadPool::run(Task first, std::stop_token stop) {
  done_ = false;
  stop_ = std::move(stop);
  failed_ = false;
  error_ = nullptr;
  pending_ = 1;
  queued_ = 1;
  queues_[0].tasks.push_back(std::move(first));
  {
    std::vector<std::jthread> workers;
    workers.reserve(queues_.size());
    for (std::size_t worker = 0; worker < queues_.size(); ++worker) {
      workers.emplace_back([this, worker] { work(worker); });
    }
  }
  if (error_) std::rethrow_exception(std::exchange(error_, nullptr));
}

void ThreadPool::submit(std::size_t worker, Task task) {
  // The caller's own task is still pending, so the undo can't bring the count to zero.
  pending_.fetch_add(1);
  try {
    std::lock_guard lock(queues_[worker].mutex);
    queues_[worker].tasks.push_back(std::move(task));
  } catch (...) {
    pending_.fetch_sub(1);
    throw;
  }
  {
    // Locked so the increment can't slip between a worker's predicate check and its wait
    // (lost wakeup).
    std::lock_guard lock(sleep_mutex_);
    queued_.fetch_add(1);
  }
  wake_.notify_one();
}

void ThreadPool::work(std::size_t worker) {
  os::run_thread_at_full_speed();
  while (true) {
    if (auto task = take(worker)) {
      if (!failed_.load(std::memory_order_relaxed) && !stop_.stop_requested()) {
        run_task(*task, worker);
      }
      task.reset();
      finish_task();
      continue;
    }
    std::unique_lock lock(sleep_mutex_);
    wake_.wait(lock, [this] { return done_ || queued_.load() > 0; });
    if (done_) return;
  }
}

void ThreadPool::run_task(Task& task, std::size_t worker) {
  try {
    task(worker);
  } catch (...) {
    const std::lock_guard lock(sleep_mutex_);
    if (!error_) error_ = std::current_exception();
    failed_.store(true, std::memory_order_relaxed);
  }
}

std::optional<ThreadPool::Task> ThreadPool::take(std::size_t worker) {
  std::optional<Task> task = pop_newest(queues_[worker]);
  for (std::size_t i = 1; !task && i < queues_.size(); ++i) {
    task = pop_oldest(queues_[(worker + i) % queues_.size()]);
  }
  if (task) queued_.fetch_sub(1);
  return task;
}

std::optional<ThreadPool::Task> ThreadPool::pop_newest(Queue& queue) {
  std::lock_guard lock(queue.mutex);
  if (queue.tasks.empty()) return std::nullopt;
  Task task = std::move(queue.tasks.back());
  queue.tasks.pop_back();
  return task;
}

std::optional<ThreadPool::Task> ThreadPool::pop_oldest(Queue& queue) {
  std::lock_guard lock(queue.mutex);
  if (queue.tasks.empty()) return std::nullopt;
  Task task = std::move(queue.tasks.front());
  queue.tasks.pop_front();
  return task;
}

// A task submits its children before it finishes, so pending_ only hits zero once the whole
// tree is done. That's the termination signal; no idle-worker counting needed.
void ThreadPool::finish_task() {
  if (pending_.fetch_sub(1) != 1) return;
  {
    std::lock_guard lock(sleep_mutex_);
    done_ = true;
  }
  wake_.notify_all();
}

}  // namespace maior
