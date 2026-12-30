#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace maior::runner {

inline constexpr std::string_view kBundleId = "local.maior.runner";
inline constexpr std::string_view kBundleName = "AtlasMaiorRunner.app";
inline constexpr std::string_view kExecutable = "maior-runner";

inline constexpr std::string_view kRequestFile = "request.json";
inline constexpr std::string_view kResultFile = "result.json";
inline constexpr std::string_view kOutputFile = "output.txt";
inline constexpr std::string_view kLockFile = "lock";
// The token of a serve request, for the server to read; removed once the server has its URL.
inline constexpr std::string_view kTokenFile = "serve-token";
inline constexpr std::string_view kLogFile = "runner.log";

struct Paths {
  std::filesystem::path apps_dir;
  std::filesystem::path launch_agents_dir;
  std::filesystem::path state_dir;

  [[nodiscard]] static Paths for_home(const std::filesystem::path& home);

  [[nodiscard]] std::filesystem::path bundle() const { return apps_dir / kBundleName; }
  [[nodiscard]] std::filesystem::path executable() const {
    return bundle() / "Contents" / "MacOS" / kExecutable;
  }
  [[nodiscard]] std::filesystem::path plist() const;
  [[nodiscard]] std::filesystem::path state_file(std::string_view name) const {
    return state_dir / name;
  }
};

[[nodiscard]] std::optional<std::filesystem::path> home_dir();

// The state holds the URL with the token for a moment: the directory gets mode 0700 and each
// file in it 0600, also when they were made before with wider modes. A link is refused, not
// followed.
[[nodiscard]] std::expected<void, std::string> prepare_state_dir(const std::filesystem::path& dir);

inline constexpr unsigned kStateFileMode = 0600;

// The whole text of a state file; nullopt if it cannot be opened.
[[nodiscard]] std::optional<std::string> read_state_file(const std::filesystem::path& path);

}  // namespace maior::runner
