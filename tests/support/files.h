#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace maior::test {

// Pattern bytes, no zeros, so APFS doesn't store the file sparse.
void write_file(const std::filesystem::path& path, std::uint64_t size);
// `size` bytes with no data but the last byte: allocated is far below the size.
void write_sparse_file(const std::filesystem::path& path, std::uint64_t size);

[[nodiscard]] std::string read_text(const std::filesystem::path& path);
void write_text(const std::filesystem::path& path, std::string_view text);
// An executable /bin/sh script.
void write_script(const std::filesystem::path& path, std::string_view body);

// utimensat on the path itself (no link following); access time too. macOS moves the birth time
// back as well when the new time is older. Windows: SetFileTime.
void set_modified_time(const std::filesystem::path& path, std::int64_t seconds);

// An absolute path for std::filesystem as it is: on Windows the \\?\ form, so that a name that ends
// in a dot or a space (or is "...") is not cut and a long path is no problem. Elsewhere the path
// itself.
[[nodiscard]] std::filesystem::path exact_path(const std::filesystem::path& path);

// Whether the system has file modes: Windows has none, and maior takes a file under the home
// folder there as private.
#if defined(_WIN32)
inline constexpr bool kFileModes = false;
#else
inline constexpr bool kFileModes = true;
#endif

// The permission bits of the path itself (lstat), and chmod. Without file modes: 0 and nothing.
[[nodiscard]] unsigned file_mode(const std::filesystem::path& path);
void set_file_mode(const std::filesystem::path& path, unsigned mode);
// The permissions of the path itself are exactly `mode`; always true without file modes.
[[nodiscard]] bool has_mode(const std::filesystem::path& path, std::filesystem::perms mode);

// Size on disk by lstat (Windows: the allocation size).
[[nodiscard]] std::uint64_t allocated_bytes(const std::filesystem::path& path);

struct CommandResult {
  int exit_code = -1;
  std::string out;
  std::string err;
  bool timed_out = false;
};

struct CommandOptions {
  // HOME of the command. Without it a command that runs the maior binary takes $HOME, which
  // must then be a test home (require_test_home).
  std::optional<std::filesystem::path> home;
  // Then the command and all it started are killed: a server that does not stop cannot hang a test.
  std::chrono::seconds timeout{120};
};

// /bin/sh runs the command in a process group of its own; cmd.exe on Windows (no time limit there).
// A command that runs the maior binary throws unless its home is a test home.
[[nodiscard]] CommandResult run_command(const std::string& shell_command,
                                        const CommandOptions& options = {});

// For the shell of run_command.
[[nodiscard]] std::string quoted(const std::filesystem::path& path);

}  // namespace maior::test
