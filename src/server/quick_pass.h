#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

namespace maior::server {

inline constexpr std::chrono::milliseconds kQuickPassBudget{150};

// Entry counts of the top two levels, for the guess of a first run.
struct QuickCounts {
  // A top item: its entries and those of its folders.
  std::unordered_map<std::string, std::uint64_t> top;
  // A folder of the second level, by top folder and name: its own entries.
  std::unordered_map<std::string, std::unordered_map<std::string, std::uint64_t>> children;
  // The order of the root listing, for the items before the walk lists the root.
  std::vector<std::string> names;
};

// Lists the root, then the folders of the top level, then those of the second level, until the
// budget is spent (checked between folders). A folder it did not reach has no count. As the walk,
// it does not enter a folder on another volume or a mount point (nor one that --cross names).
[[nodiscard]] QuickCounts quick_pass(const std::filesystem::path& root,
                                     std::chrono::milliseconds budget, std::stop_token stop);

}  // namespace maior::server
