#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace maior::ssh {

inline constexpr std::size_t kMaxHostNames = 200;
inline constexpr std::size_t kMaxConfigBytes = 1024 * 1024;

// The names of the Host lines of <home>/.ssh/config and of its Include files inside <home>/.ssh,
// in the order found, each once: no pattern (*, ?, !) and nothing that fails valid_host. Reads no
// other file and at most kMaxConfigBytes in all.
[[nodiscard]] std::vector<std::string> config_host_names(const std::filesystem::path& home);

}  // namespace maior::ssh
