#pragma once

#include <cstdint>
#include <limits>

namespace maior {

// A file system can report any 64-bit size (FUSE gives what its server says): sizes and their sums
// stop at the largest value instead of wrapping to a small one.
[[nodiscard]] constexpr std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) {
  const std::uint64_t sum = a + b;
  return sum < a ? std::numeric_limits<std::uint64_t>::max() : sum;
}

// Bytes of a count of 512-byte blocks.
[[nodiscard]] constexpr std::uint64_t blocks_to_bytes(std::uint64_t blocks) {
  constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
  return blocks > kMax / 512 ? kMax : blocks * 512;
}

}  // namespace maior
