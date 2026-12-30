#pragma once

// Helpers of the Windows OS files (windows.cpp, windows_process.cpp); nothing else includes it.

// winsock2.h before windows.h.
// clang-format off
#include <winsock2.h>
#include <windows.h>
// clang-format on

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "util/drive_review.h"
#include "util/fd.h"
#include "util/unix_time.h"

namespace maior::os::win {

[[nodiscard]] inline std::error_code win_error(DWORD code) {
  return {static_cast<int>(code), std::system_category()};
}

[[nodiscard]] inline std::error_code last_win_error() { return win_error(::GetLastError()); }

[[nodiscard]] inline std::error_code errno_code(int value) {
  return {value, std::generic_category()};
}

[[nodiscard]] inline HANDLE handle_of(const Fd& fd) { return reinterpret_cast<HANDLE>(fd.get()); }

[[nodiscard]] inline Fd own(HANDLE handle) {
  return Fd(handle == INVALID_HANDLE_VALUE ? -1 : reinterpret_cast<Fd::Value>(handle));
}

// Text that is not valid UTF-8 or UTF-16 is converted with U+FFFD in place of the bad part.
[[nodiscard]] std::wstring to_wide(std::string_view text);
[[nodiscard]] std::string to_utf8(std::wstring_view text);

// A path as the tree keeps it: UTF-8 with '/' between the parts.
[[nodiscard]] std::string tree_path(std::wstring_view path);

// The absolute path with the \\?\ prefix, so that no MAX_PATH limit applies.
[[nodiscard]] std::wstring long_path(const std::filesystem::path& path, std::error_code& error);

[[nodiscard]] std::optional<DriveReview> review_identity(FileIdentity id,
                                                         std::uint64_t creation_ticks, PSID account,
                                                         PSID owner, SID_NAME_USE kind);

// 100 ns ticks since 1601 to Unix seconds; 0 (no time) to kNoTime.
[[nodiscard]] inline UnixTime unix_time(std::int64_t ticks) {
  constexpr std::int64_t kUnixEpoch = 116'444'736'000'000'000;
  if (ticks == 0) return kNoTime;
  return to_unix_time((ticks - kUnixEpoch) / 10'000'000);
}

[[nodiscard]] inline UnixTime unix_time(const FILETIME& time) {
  return unix_time(
      static_cast<std::int64_t>((std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime));
}

// A symbolic link, a junction or a volume mount point: a reparse point that names another place.
// Other tags (cloud files, deduplicated files) are files and folders of their own.
[[nodiscard]] inline bool is_link(DWORD attributes, DWORD reparse_tag) {
  return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && IsReparseTagNameSurrogate(reparse_tag);
}

}  // namespace maior::os::win
