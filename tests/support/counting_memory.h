#pragma once

#include <atomic>
#include <cstddef>
#include <memory_resource>
#include <new>

namespace maior::test {

// Counts what is taken and not yet given back. The scan workers use it at the same time.
class CountingMemory final : public std::pmr::memory_resource {
 public:
  [[nodiscard]] std::size_t bytes() const { return bytes_; }
  [[nodiscard]] std::size_t blocks() const { return blocks_; }
  [[nodiscard]] std::size_t total_blocks() const { return total_blocks_; }

 private:
  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    bytes_ += bytes;
    ++blocks_;
    ++total_blocks_;
    return std::pmr::new_delete_resource()->allocate(bytes, alignment);
  }
  void do_deallocate(void* block, std::size_t bytes, std::size_t alignment) override {
    bytes_ -= bytes;
    --blocks_;
    std::pmr::new_delete_resource()->deallocate(block, bytes, alignment);
  }
  [[nodiscard]] bool do_is_equal(const memory_resource& other) const noexcept override {
    return this == &other;
  }

  std::atomic<std::size_t> bytes_ = 0;
  std::atomic<std::size_t> blocks_ = 0;
  std::atomic<std::size_t> total_blocks_ = 0;
};

// Gives the first `blocks` blocks, then fails as a full memory would; 0: every block fails.
class FailingMemory final : public std::pmr::memory_resource {
 public:
  explicit FailingMemory(int blocks = 0) : left_(blocks) {}

 private:
  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    if (left_.fetch_sub(1) <= 0) throw std::bad_alloc();
    return std::pmr::new_delete_resource()->allocate(bytes, alignment);
  }
  void do_deallocate(void* block, std::size_t bytes, std::size_t alignment) override {
    std::pmr::new_delete_resource()->deallocate(block, bytes, alignment);
  }
  [[nodiscard]] bool do_is_equal(const memory_resource& other) const noexcept override {
    return this == &other;
  }

  std::atomic<int> left_;
};

}  // namespace maior::test
