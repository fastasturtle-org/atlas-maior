#pragma once

#include <span>
#include <string_view>

namespace maior::ssh {

// Immutable bytes linked into this build. A CLI built for a remote host
// contains no further payloads. The views live for the process lifetime.
struct LinuxImage {
  std::string_view arch;  // Linux uname -m: x86_64 or aarch64
  std::string_view sha256;
  std::string_view bytes;
};

[[nodiscard]] std::span<const LinuxImage> linux_images();

}  // namespace maior::ssh
