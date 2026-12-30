#pragma once

#include <cstdint>

namespace maior::test {

// A port on 127.0.0.1 that is free now. It lies below 49152, where macOS takes the ports for
// port 0 and for outgoing connections, so no other test gets it between this check and its use.
// Random, so that parallel callers do not pick the same one.
[[nodiscard]] std::uint16_t fixed_port();

}  // namespace maior::test
