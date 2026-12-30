#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace maior::server {

// One place that a delete reached. Only the path of the place, never the names inside it.
struct DeleteLogLine {
  std::string path;
  std::uint64_t bytes = 0;                // removed, on disk
  std::uint64_t files = 0;                // removed
  std::string result;                     // "done", "partial: <counts>" or "skipped: <reason>"
  std::optional<std::size_t> set_places;  // the places of a set delete
};

inline constexpr std::uint64_t kDeleteLogLimit = 1 << 20;

// <home>/.local/state/maior/deletes.log; nullopt without a home folder.
[[nodiscard]] std::optional<std::filesystem::path> default_delete_log_file();

// One JSON object per line.
[[nodiscard]] std::string delete_log_text(std::span<const DeleteLogLine> lines,
                                          std::chrono::system_clock::time_point now);

// Appends the lines (see os::append_private_file: mode 0600, one older file <file>.1 past
// kDeleteLogLimit). Gives the reason when that failed; it never throws.
[[nodiscard]] std::optional<std::string> append_delete_log(
    const std::filesystem::path& file, std::span<const DeleteLogLine> lines,
    std::chrono::system_clock::time_point now = std::chrono::system_clock::now());

}  // namespace maior::server
