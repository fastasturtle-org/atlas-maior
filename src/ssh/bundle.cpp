#include "ssh/bundle.h"

#include <bit>
#include <cstdint>

namespace maior::ssh {

std::span<const LinuxImage> linux_images() {
#ifdef MAIOR_SSH_BUNDLE
#include "linux_images.inc"
#else
  return {};
#endif
}

}  // namespace maior::ssh
