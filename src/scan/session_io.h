#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace maior::os {

// Both peers run on this machine. A size prefix permits newlines in JSON and
// bounds allocations before any response or request is parsed.
inline constexpr std::size_t kMaxLocalRequest = 1024 * 1024;
inline constexpr std::size_t kMaxLocalAnswer = 32 * 1024 * 1024;

class LocalWire {
 public:
  bool send(std::string_view text, std::size_t limit) {
    if (text.empty() || text.size() > limit) return false;
    auto length = static_cast<std::uint32_t>(text.size());
    return write(&length, sizeof(length)) && write(text.data(), text.size());
  }

  std::optional<std::string> receive(std::size_t limit) {
    std::uint32_t length = 0;
    if (!read(&length, sizeof(length)) || length == 0 || length > limit) return std::nullopt;
    std::string text(length, '\0');
    if (!read(text.data(), text.size())) return std::nullopt;
    return text;
  }

 protected:
  ~LocalWire() = default;
  bool read(void* buffer, std::size_t size) {
    return transfer(static_cast<char*>(buffer), size, false);
  }
  bool write(const void* buffer, std::size_t size) {
    return transfer(static_cast<char*>(const_cast<void*>(buffer)), size, true);
  }

 private:
  virtual bool transfer(char* buffer, std::size_t size, bool writing) = 0;
};

}  // namespace maior::os
