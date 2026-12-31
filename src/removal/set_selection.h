#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

namespace maior::removal {

inline constexpr std::size_t kMaxSetEntries = 10000;

// Positions in the reviewed revision, ordered by member entry number. Exclusions have no bit.
struct MemberMask {
  std::vector<bool> selected;
};

using EntryNumbers = std::span<const std::uint64_t>;
using SetSelection = std::variant<EntryNumbers, MemberMask>;

}  // namespace maior::removal
