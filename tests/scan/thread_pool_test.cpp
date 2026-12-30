#include "scan/thread_pool.h"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <vector>

namespace maior {
namespace {

// Each task starts `fan_out` children until `depth` reaches zero.
struct TreeOfTasks {
  ThreadPool& pool;
  std::vector<std::uint64_t>& per_worker;
  int fan_out;

  void start(std::size_t worker, int depth) {
    ++per_worker[worker];
    if (depth == 0) return;
    for (int i = 0; i < fan_out; ++i) {
      pool.submit(worker, [this, depth](std::size_t w) { start(w, depth - 1); });
    }
  }
};

std::uint64_t tree_size(int fan_out, int depth) {
  std::uint64_t total = 0;
  std::uint64_t level = 1;
  for (int d = 0; d <= depth; ++d) {
    total += level;
    level *= static_cast<std::uint64_t>(fan_out);
  }
  return total;
}

TEST_CASE("all tasks run, also the tasks that tasks start") {
  for (const std::size_t threads : {1, 2, 4, 8}) {
    INFO(threads);
    ThreadPool pool(threads);
    std::vector<std::uint64_t> per_worker(pool.size());
    TreeOfTasks tree{pool, per_worker, 4};
    pool.run([&](std::size_t worker) { tree.start(worker, 6); });
    std::uint64_t total = 0;
    for (const std::uint64_t n : per_worker) total += n;
    CHECK(total == tree_size(4, 6));
  }
}

TEST_CASE("idle workers steal tasks") {
  ThreadPool pool(4);
  std::vector<std::uint64_t> per_worker(pool.size());
  pool.run([&](std::size_t worker) {
    for (int i = 0; i < 64; ++i) {
      pool.submit(worker, [&](std::size_t w) {
        ++per_worker[w];
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      });
    }
  });
  std::size_t busy = 0;
  std::uint64_t total = 0;
  for (const std::uint64_t n : per_worker) {
    busy += n > 0 ? 1 : 0;
    total += n;
  }
  CHECK(total == 64);
  CHECK(busy > 1);
}

TEST_CASE("a pool runs again after a run") {
  ThreadPool pool(3);
  std::atomic<int> count = 0;
  for (int round = 0; round < 3; ++round) {
    pool.run([&](std::size_t worker) {
      for (int i = 0; i < 10; ++i) pool.submit(worker, [&](std::size_t) { ++count; });
    });
  }
  CHECK(count == 30);
}

TEST_CASE("a task that throws ends the run with its exception, and the pool runs again") {
  ThreadPool pool(4);
  std::atomic<int> count = 0;
  const auto failing = [&](std::size_t worker) {
    for (int i = 0; i < 100; ++i) {
      pool.submit(worker, [&, i](std::size_t) {
        ++count;
        if (i == 10) throw std::length_error("too large");
      });
    }
  };
  CHECK_THROWS_AS(pool.run(failing), std::length_error);
  CHECK(count <= 100);

  count = 0;
  pool.run([&](std::size_t worker) {
    for (int i = 0; i < 10; ++i) pool.submit(worker, [&](std::size_t) { ++count; });
  });
  CHECK(count == 10);
}

TEST_CASE("a stop request drops the tasks left") {
  ThreadPool pool(2);
  std::stop_source stop;
  std::atomic<int> count = 0;
  pool.run(
      [&](std::size_t worker) {
        for (int i = 0; i < 1000; ++i) {
          pool.submit(worker, [&](std::size_t) {
            if (++count == 5) stop.request_stop();
          });
        }
      },
      stop.get_token());
  CHECK(count >= 5);
  CHECK(count < 1000);

  std::stop_source stopped;
  stopped.request_stop();
  bool ran = false;
  pool.run([&](std::size_t) { ran = true; }, stopped.get_token());
  CHECK_FALSE(ran);
}

TEST_CASE("zero threads means one thread") { CHECK(ThreadPool(0).size() == 1); }

}  // namespace
}  // namespace maior
