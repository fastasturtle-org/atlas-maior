#include "util/siphash.h"

#include <bit>

namespace maior {
namespace {

struct State {
  std::uint64_t v0, v1, v2, v3;

  void round() {
    v0 += v1;
    v1 = std::rotl(v1, 13);
    v1 ^= v0;
    v0 = std::rotl(v0, 32);
    v2 += v3;
    v3 = std::rotl(v3, 16);
    v3 ^= v2;
    v0 += v3;
    v3 = std::rotl(v3, 21);
    v3 ^= v0;
    v2 += v1;
    v1 = std::rotl(v1, 17);
    v1 ^= v2;
    v2 = std::rotl(v2, 32);
  }

  void add(std::uint64_t word) {
    v3 ^= word;
    round();
    round();
    v0 ^= word;
  }
};

std::uint64_t little_endian(std::string_view bytes) {
  std::uint64_t word = 0;
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    word |= std::uint64_t(static_cast<unsigned char>(bytes[i])) << (8 * i);
  }
  return word;
}

}  // namespace

std::uint64_t siphash24(const SipKey& key, std::string_view data) {
  State s{.v0 = 0x736f6d6570736575ULL ^ key[0],
          .v1 = 0x646f72616e646f6dULL ^ key[1],
          .v2 = 0x6c7967656e657261ULL ^ key[0],
          .v3 = 0x7465646279746573ULL ^ key[1]};
  const std::uint64_t length = data.size();
  while (data.size() >= 8) {
    s.add(little_endian(data.substr(0, 8)));
    data.remove_prefix(8);
  }
  s.add(little_endian(data) | (length << 56));
  s.v2 ^= 0xff;
  for (int i = 0; i < 4; ++i) s.round();
  return s.v0 ^ s.v1 ^ s.v2 ^ s.v3;
}

}  // namespace maior
