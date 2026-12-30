#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <span>
#include <type_traits>
#include <utility>

namespace maior {

// A fixed-size array that owns one block of a memory resource and gives it back when it dies.
// Moving it moves the block, whatever the resource: unlike a pmr container, a move never copies.
template <class T>
  requires std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>
class Buffer {
 public:
  Buffer() = default;
  explicit Buffer(std::size_t size,
                  std::pmr::memory_resource* memory = std::pmr::get_default_resource())
      : memory_(memory), size_(size) {
    if (size_ == 0) return;
    data_ = static_cast<T*>(memory_->allocate(size_ * sizeof(T), alignof(T)));
    std::uninitialized_value_construct_n(data_, size_);
  }
  Buffer(std::span<const T> values,
         std::pmr::memory_resource* memory = std::pmr::get_default_resource())
      : Buffer(values.size(), memory) {
    std::ranges::copy(values, data_);
  }

  Buffer(Buffer&& other) noexcept
      : memory_(other.memory_),
        data_(std::exchange(other.data_, nullptr)),
        size_(std::exchange(other.size_, 0)) {}
  Buffer& operator=(Buffer&& other) noexcept {
    if (this != &other) {
      release();
      memory_ = other.memory_;
      data_ = std::exchange(other.data_, nullptr);
      size_ = std::exchange(other.size_, 0);
    }
    return *this;
  }
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;
  ~Buffer() { release(); }

  [[nodiscard]] std::size_t size() const { return size_; }
  [[nodiscard]] bool empty() const { return size_ == 0; }
  [[nodiscard]] T* data() { return data_; }
  [[nodiscard]] const T* data() const { return data_; }
  [[nodiscard]] T& operator[](std::size_t index) { return data_[index]; }
  [[nodiscard]] const T& operator[](std::size_t index) const { return data_[index]; }
  [[nodiscard]] T* begin() { return data_; }
  [[nodiscard]] T* end() { return data_ + size_; }
  [[nodiscard]] const T* begin() const { return data_; }
  [[nodiscard]] const T* end() const { return data_ + size_; }

 private:
  void release() {
    if (data_ != nullptr) memory_->deallocate(data_, size_ * sizeof(T), alignof(T));
    data_ = nullptr;
    size_ = 0;
  }

  std::pmr::memory_resource* memory_ = std::pmr::get_default_resource();
  T* data_ = nullptr;
  std::size_t size_ = 0;
};

}  // namespace maior
