#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <string_view>

#include "server/web_assets.h"

namespace maior::server {
namespace {

std::string_view asset(std::string_view path) {
  const auto assets = web_assets();
  const auto found = std::ranges::find(assets, path, &api::Asset::path);
  REQUIRE(found != assets.end());
  return found->bytes;
}

TEST_CASE("a file over 64 KB embeds whole, byte for byte") {
  const std::string_view big = asset("big.js");
  // make_dist.cmake writes a line end after the bytes.
  REQUIRE(big.size() == 200001);
  CHECK(big.back() == '\n');
  for (std::size_t i = 0; i + 1 < big.size(); ++i) {
    if (static_cast<unsigned char>(big[i]) != i % 255 + 1) FAIL("byte " << i);
  }
}

TEST_CASE("small and empty files embed") {
  CHECK(asset("index.html") == "<!doctype html><title>t</title>");
  CHECK(asset("empty.txt").empty());
}

}  // namespace
}  // namespace maior::server
