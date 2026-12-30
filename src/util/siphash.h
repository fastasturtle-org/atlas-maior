#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace maior {

using SipKey = std::array<std::uint64_t, 2>;

// SipHash-2-4 (Aumasson and Bernstein, 2012) with a 64-bit result.
[[nodiscard]] std::uint64_t siphash24(const SipKey& key, std::string_view data);

}  // namespace maior
