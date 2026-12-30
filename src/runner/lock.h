#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

namespace maior::runner {

// One request at a time. The file holds the owner's pid, so a lock left by a crashed runner
// shows up via kill(pid, 0) and gets taken over.
class Lock {
 public:
  [[nodiscard]] static std::expected<Lock, std::string> acquire(
      const std::filesystem::path& state_dir, int pid);

  Lock(Lock&& other) noexcept : path_(std::exchange(other.path_, {})) {}
  Lock& operator=(Lock&&) = delete;
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  ~Lock();

 private:
  explicit Lock(std::filesystem::path path) : path_(std::move(path)) {}

  std::filesystem::path path_;
};

[[nodiscard]] std::optional<int> lock_holder(const std::filesystem::path& state_dir);

[[nodiscard]] std::string busy_message(int pid);

}  // namespace maior::runner
