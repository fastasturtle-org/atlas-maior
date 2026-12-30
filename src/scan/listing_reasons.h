#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace maior {

// First matching reason owns the listing, its time and its entry count.
// Keep the order in sync with the diagnostic keys in cli/report.cpp.
enum class ListingReason {
  dir_attribute_list,
  dir_reparse,
  child_attribute_list,
  child_extension,
  child_reparse,
  multiple_names,
  dos_alias,
  other_link_count,
  incomplete_child,
  missing_row,
  usn_missing,
  usn_changed,
  id_changed,
  parent_changed,
  type_changed,
  name_changed,
  folder_identity,
  folder_modified,
  unconfirmed_row,
  row_parent,
  row_limit,
  invalid_name,
  count
};

using ListingMask = std::uint32_t;
constexpr auto kListingReasons = static_cast<std::size_t>(ListingReason::count);
static_assert(kListingReasons <= 32);
constexpr ListingMask listing_bit(ListingReason reason) {
  return ListingMask{1} << static_cast<unsigned>(reason);
}

struct ListingCount {
  std::uint64_t elapsed_ns = 0;
  std::uint32_t entries = 0;
  std::uint32_t primary = 0;
  std::uint32_t any = 0;
  std::uint32_t only = 0;
};

struct ListingBreakdown {
  std::array<ListingCount, kListingReasons> counts{};

  ListingCount& operator[](ListingReason reason) {
    return counts[static_cast<std::size_t>(reason)];
  }
  const ListingCount& operator[](ListingReason reason) const {
    return counts[static_cast<std::size_t>(reason)];
  }

  void record(ListingMask reasons, std::uint32_t entries, std::uint64_t elapsed_ns) {
    if (!reasons) return;
    auto& first = counts[std::countr_zero(reasons)];
    ++first.primary;
    first.entries += entries;
    first.elapsed_ns += elapsed_ns;
    if (std::has_single_bit(reasons)) ++first.only;
    for (; reasons; reasons &= reasons - 1) ++counts[std::countr_zero(reasons)].any;
  }
};

}  // namespace maior
