#include "support/ports.h"

#include <httplib.h>

#include <random>
#include <stdexcept>

namespace maior::test {

std::uint16_t fixed_port() {
  std::random_device seed;
  std::mt19937 random(seed());
  std::uniform_int_distribution<int> pick(20000, 49151);
  for (int attempt = 0; attempt < 100; ++attempt) {
    const int port = pick(random);
    httplib::Server probe;
    // No SO_REUSEPORT: it would bind a port that another such socket holds.
    probe.set_socket_options([](socket_t) {});
    const bool free = probe.bind_to_port("127.0.0.1", port);
    probe.stop();
    if (free) return static_cast<std::uint16_t>(port);
  }
  throw std::runtime_error("no free port below 49152");
}

}  // namespace maior::test
