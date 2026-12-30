#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <vector>

namespace maior {

// Work-stealing pool for tasks that spawn tasks. An owner pops its newest task (LIFO keeps the
// walk depth-first and the open fd count low); a thief steals the oldest, usually the biggest
// subtree. Each queue has its own lock; submit() also takes the shared sleep lock for a moment,
// against a lost wakeup. A scan spends under 2 % of its CPU time in user space: this is cheap.
class ThreadPool {
 public:
  using Task = std::function<void(std::size_t worker)>;

  explicit ThreadPool(std::size_t threads);

  [[nodiscard]] std::size_t size() const { return queues_.size(); }

  // Runs `first` and every task it submits, until none is left. After a stop request or after a
  // task throws, the tasks left are dropped, and the first exception is thrown here again.
  void run(Task first, std::stop_token stop = {});

  // Call only from inside a task, with the worker index that task was given.
  void submit(std::size_t worker, Task task);

 private:
  // 128 bytes is the cache line on Apple silicon: no false sharing between workers' queues.
  struct alignas(128) Queue {
    std::mutex mutex;
    std::deque<Task> tasks;
  };

  void work(std::size_t worker);
  void run_task(Task& task, std::size_t worker);
  [[nodiscard]] std::optional<Task> take(std::size_t worker);
  [[nodiscard]] std::optional<Task> pop_newest(Queue& queue);
  [[nodiscard]] std::optional<Task> pop_oldest(Queue& queue);
  void finish_task();

  std::vector<Queue> queues_;
  std::atomic<std::size_t> pending_{0};
  std::atomic<std::int64_t> queued_{0};  // signed: a thief can decrement before submit's increment
  std::mutex sleep_mutex_;
  std::condition_variable wake_;
  bool done_ = false;
  std::stop_token stop_;
  std::atomic<bool> failed_{false};
  std::exception_ptr error_;  // the first one; under sleep_mutex_
};

}  // namespace maior
