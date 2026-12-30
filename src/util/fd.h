#pragma once

#if defined(_WIN32)
#include <cstdint>
#else
#include <unistd.h>
#endif

#include <cerrno>
#include <expected>
#include <system_error>
#include <type_traits>
#include <utility>

#if defined(_WIN32)
// The one call of <windows.h> that Fd needs, without the macros of that header.
extern "C" __declspec(dllimport) int __stdcall CloseHandle(void* handle);
#endif

namespace maior {

// Owns a file descriptor; on Windows a HANDLE, kept as an integer.
class Fd {
 public:
#if defined(_WIN32)
  using Value = std::intptr_t;
#else
  using Value = int;
#endif

  Fd() = default;
  explicit Fd(Value fd) : fd_(fd) {}
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  Fd& operator=(Fd&& other) noexcept {
    if (this != &other) {
      reset();
      fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
  }
  ~Fd() { reset(); }

  [[nodiscard]] Value get() const { return fd_; }

 private:
#if defined(_WIN32)
  // -1 is INVALID_HANDLE_VALUE; some calls give 0 (NULL) for no handle.
  void reset() {
    if (fd_ != -1 && fd_ != 0) ::CloseHandle(reinterpret_cast<void*>(fd_));
    fd_ = -1;
  }
#else
  // No EINTR retry: on macOS the fd may already be gone when close() reports EINTR, and a
  // retry could close a descriptor another thread has just been given.
  void reset() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
  }
#endif

  Value fd_ = -1;
};

[[nodiscard]] inline std::error_code last_error() { return {errno, std::generic_category()}; }

// For calls that return -1 and set errno. EINTR means a signal got in before the call did any
// work, so it's safe to just go again.
template <class Call>
[[nodiscard]] std::expected<std::invoke_result_t<Call&>, std::error_code> retry_eintr(Call call) {
  while (true) {
    const auto result = call();
    if (result >= 0) return result;
    if (errno != EINTR) return std::unexpected(last_error());
  }
}

}  // namespace maior
