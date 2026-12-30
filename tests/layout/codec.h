#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "layout/layout.h"

namespace maior::layout {

// A bit per node with rank in O(1): the count of ones before each 64-bit word. 0.19 bytes per
// node; a count every 512 bits (0.13 bytes) made a walk that reads two such bits 1.5 times slower.
class BitRank {
 public:
  BitRank() = default;
  explicit BitRank(const std::vector<bool>& bits) : size_(bits.size()) {
    words_.assign(bits.size() / 64 + 1, 0);
    for (std::size_t i = 0; i < bits.size(); ++i) {
      if (bits[i]) words_[i / 64] |= 1ULL << (i % 64);
    }
    counts_.reserve(words_.size());
    std::uint32_t total = 0;
    for (const std::uint64_t word : words_) {
      counts_.push_back(total);
      total += static_cast<std::uint32_t>(std::popcount(word));
    }
    ones_ = total;
  }

  [[nodiscard]] bool test(std::size_t i) const { return (words_[i / 64] >> (i % 64)) & 1U; }
  [[nodiscard]] std::size_t size() const { return size_; }
  [[nodiscard]] std::size_t ones() const { return ones_; }

  // Ones before i.
  [[nodiscard]] std::uint32_t rank(std::size_t i) const {
    const std::uint64_t below = words_[i / 64] & ((1ULL << (i % 64)) - 1);
    return counts_[i / 64] + static_cast<std::uint32_t>(std::popcount(below));
  }

  // The position of the one with rank k (k < ones()).
  [[nodiscard]] std::size_t select(std::uint32_t k) const {
    const auto w =
        static_cast<std::size_t>(std::ranges::upper_bound(counts_, k) - counts_.begin() - 1);
    std::uint64_t word = words_[w];
    for (std::uint32_t skip = k - counts_[w]; skip > 0; --skip) word &= word - 1;
    return w * 64 + static_cast<std::size_t>(std::countr_zero(word));
  }

  [[nodiscard]] std::size_t bytes() const {
    return capacity_bytes(words_) + capacity_bytes(counts_);
  }

 private:
  std::vector<std::uint64_t> words_;
  std::vector<std::uint32_t> counts_;
  std::size_t size_ = 0;
  std::uint32_t ones_ = 0;
};

// 32 bits for each value, in units of a power of two; a value that does not fit goes to a sorted
// side table.
class Escaped32 {
 public:
  explicit Escaped32(std::uint64_t unit = 1) : shift_(std::countr_zero(unit)) {}

  void push_back(std::uint64_t value) {
    if ((value & ((1ULL << shift_) - 1)) == 0 && (value >> shift_) < kEscape) {
      values_.push_back(static_cast<std::uint32_t>(value >> shift_));
      return;
    }
    escaped_at_.push_back(static_cast<std::uint32_t>(values_.size()));
    escaped_.push_back(value);
    values_.push_back(kEscape);
  }

  void shrink() {
    values_.shrink_to_fit();
    escaped_at_.shrink_to_fit();
    escaped_.shrink_to_fit();
  }

  [[nodiscard]] std::uint64_t operator[](std::size_t i) const {
    const std::uint32_t value = values_[i];
    if (value != kEscape) [[likely]]
      return std::uint64_t{value} << shift_;
    const auto at = std::ranges::lower_bound(escaped_at_, static_cast<std::uint32_t>(i));
    return escaped_[static_cast<std::size_t>(at - escaped_at_.begin())];
  }

  [[nodiscard]] std::size_t size() const { return values_.size(); }
  [[nodiscard]] std::size_t escapes() const { return escaped_.size(); }
  [[nodiscard]] std::size_t bytes() const {
    return capacity_bytes(values_) + capacity_bytes(escaped_at_) + capacity_bytes(escaped_);
  }

 private:
  static constexpr std::uint32_t kEscape = std::numeric_limits<std::uint32_t>::max();

  int shift_ = 0;
  std::vector<std::uint32_t> values_;
  std::vector<std::uint32_t> escaped_at_;
  std::vector<std::uint64_t> escaped_;
};

// Unsigned values of 1 to 4 bytes each, the width set by the largest.
class PackedIds {
 public:
  PackedIds() = default;
  explicit PackedIds(const std::vector<std::uint32_t>& values) {
    const std::uint32_t largest = values.empty() ? 0 : std::ranges::max(values);
    width_ = std::max<std::size_t>(1, (std::bit_width(largest) + 7) / 8);
    mask_ = width_ == 4 ? 0xffffffffU : (1U << (8 * width_)) - 1;
    bytes_.assign(values.size() * width_ + 3, 0);
    for (std::size_t i = 0; i < values.size(); ++i) {
      std::memcpy(bytes_.data() + i * width_, &values[i], width_);
    }
  }

  [[nodiscard]] std::uint32_t operator[](std::size_t i) const {
    std::uint32_t value = 0;
    std::memcpy(&value, bytes_.data() + i * width_, 4);
    return value & mask_;
  }

  [[nodiscard]] std::size_t width() const { return width_; }
  [[nodiscard]] std::size_t bytes() const { return capacity_bytes(bytes_); }

 private:
  std::vector<std::uint8_t> bytes_;
  std::size_t width_ = 1;
  std::uint32_t mask_ = 0xff;
};

inline void put_varint(std::vector<std::uint8_t>& out, std::uint64_t value) {
  while (value >= 0x80) {
    out.push_back(static_cast<std::uint8_t>(value | 0x80));
    value >>= 7;
  }
  out.push_back(static_cast<std::uint8_t>(value));
}

inline std::uint64_t get_varint(const std::uint8_t*& at) {
  std::uint64_t value = 0;
  for (int shift = 0;; shift += 7) {
    const std::uint8_t byte = *at++;
    value |= std::uint64_t{byte & 0x7fU} << shift;
    if (byte < 0x80) return value;
  }
}

inline std::uint64_t zigzag(std::int64_t value) {
  return (static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63);
}

inline std::int64_t unzigzag(std::uint64_t value) {
  return static_cast<std::int64_t>(value >> 1) ^ -static_cast<std::int64_t>(value & 1);
}

// Names front-coded against the one before, a full name every kBlock: per entry the length of
// the shared prefix, the length of the rest and the rest.
class FrontCoded {
 public:
  static constexpr std::size_t kBlock = 16;

  void push_back(std::string_view name) {
    std::size_t shared = 0;
    if (count_ % kBlock == 0) {
      starts_.push_back(static_cast<std::uint32_t>(bytes_.size()));
    } else {
      while (shared < name.size() && shared < last_.size() && name[shared] == last_[shared]) {
        ++shared;
      }
    }
    put_varint(bytes_, shared);
    put_varint(bytes_, name.size() - shared);
    bytes_.insert(bytes_.end(), name.begin() + static_cast<std::ptrdiff_t>(shared), name.end());
    last_.assign(name);
    ++count_;
  }

  void shrink() {
    bytes_.shrink_to_fit();
    starts_.shrink_to_fit();
    last_ = {};
  }

  // Goes on from scratch when it holds entry i - 1 of the same block.
  std::string_view get(std::size_t i, NameScratch& scratch) const {
    const auto entry = static_cast<std::uint32_t>(i);
    std::size_t from = i - i % kBlock;
    const std::uint8_t* at = bytes_.data() + starts_[i / kBlock];
    if (scratch.node + 1 == entry && i % kBlock != 0) {
      from = i;
      at = bytes_.data() + scratch.offset;
    } else {
      scratch.text.clear();
    }
    for (std::size_t k = from; k <= i; ++k) {
      const std::uint64_t shared = get_varint(at);
      const std::uint64_t rest = get_varint(at);
      scratch.text.resize(shared);
      scratch.text.append(reinterpret_cast<const char*>(at), rest);
      at += rest;
    }
    scratch.node = entry;
    scratch.offset = static_cast<std::size_t>(at - bytes_.data());
    return scratch.text;
  }

  // fn(i, name) for every entry in order.
  template <class F>
  void for_each(F&& fn) const {
    std::string text;
    const std::uint8_t* at = bytes_.data();
    for (std::size_t i = 0; i < count_; ++i) {
      const std::uint64_t shared = get_varint(at);
      const std::uint64_t rest = get_varint(at);
      text.resize(shared);
      text.append(reinterpret_cast<const char*>(at), rest);
      at += rest;
      fn(static_cast<std::uint32_t>(i), std::string_view(text));
    }
  }

  [[nodiscard]] std::size_t size() const { return count_; }
  [[nodiscard]] std::size_t bytes() const {
    return capacity_bytes(bytes_) + capacity_bytes(starts_);
  }

 private:
  std::vector<std::uint8_t> bytes_;
  std::vector<std::uint32_t> starts_;
  std::string last_;
  std::size_t count_ = 0;
};

}  // namespace maior::layout
