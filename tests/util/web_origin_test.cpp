#include "util/web_origin.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

namespace maior {
namespace {

TEST_CASE("an origin keeps the scheme, the host and a port") {
  const auto origin = parse_web_origin("http://maior.localhost:1355");
  REQUIRE(origin);
  CHECK(origin->origin == "http://maior.localhost:1355");
  CHECK(origin->host == "maior.localhost:1355");

  const auto slash = parse_web_origin("HTTPS://Map.Example.test/");
  REQUIRE(slash);
  CHECK(slash->origin == "https://map.example.test");
  CHECK(slash->host == "map.example.test");
}

TEST_CASE("the default port of the scheme is left out, as browsers do") {
  CHECK(parse_web_origin("http://a.localhost:80")->host == "a.localhost");
  CHECK(parse_web_origin("https://a.localhost:443")->origin == "https://a.localhost");
  CHECK(parse_web_origin("https://a.localhost:80")->host == "a.localhost:80");
  CHECK(parse_web_origin("http://a.localhost:01355")->host == "a.localhost:1355");
}

TEST_CASE("anything more than an origin is rejected") {
  for (const std::string url :
       {"", "maior.localhost:1355", "ftp://a.localhost", "http://", "http://:1355",
        "http://a.localhost:", "http://a.localhost:0", "http://a.localhost:65536",
        "http://a.localhost:x", "http://a.localhost/map", "http://a.localhost/?token=1",
        "http://user@a.localhost", "http://[::1]:1355", "http://a b.localhost",
        "http://a.localhost:1355//"}) {
    CAPTURE(url);
    CHECK_FALSE(parse_web_origin(url));
  }
}

}  // namespace
}  // namespace maior
