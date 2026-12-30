#include "util/arg_reader.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <vector>

namespace maior {
namespace {

TEST_CASE("a count is decimal digits only") {
  CHECK(parse_count("0") == 0);
  CHECK(parse_count("007") == 7);
  CHECK(parse_count("18446744073709551615") == UINT64_MAX);
  for (const std::string_view bad :
       {"", "-1", "+1", " 1", "1 ", "1.5", "0x10", "18446744073709551616"}) {
    CHECK_FALSE(parse_count(bad));
  }
}

TEST_CASE("options with a value in the same or the next argument are read") {
  const std::vector<std::string_view> args{"--runs", "3", "--tool=du", "path", "--cold"};
  ArgReader reader(args);
  CHECK(reader.next() == "--runs");
  CHECK(reader.count() == 3);
  CHECK(reader.next() == "--tool");
  CHECK(reader.has_inline_value());
  CHECK(reader.value() == "du");
  CHECK(reader.next() == "path");
  CHECK_FALSE(reader.has_inline_value());
  CHECK(reader.next() == "--cold");
  CHECK(reader.done());
  CHECK_FALSE(reader.value());
}

TEST_CASE("after -- every argument is a positional") {
  const std::vector<std::string_view> args{"--json", "--", "--threads=2", "--", "-"};
  ArgReader reader(args);
  CHECK(reader.next() == "--json");
  CHECK_FALSE(reader.positional());
  CHECK(reader.next() == "--");
  CHECK_FALSE(reader.positional());
  for (const std::string_view rest : {"--threads=2", "--", "-"}) {
    CHECK(reader.next() == rest);
    CHECK(reader.positional());
    CHECK_FALSE(reader.has_inline_value());
  }
  CHECK(reader.done());
}

TEST_CASE("a count must be a whole number") {
  const std::vector<std::string_view> args{"--runs=x", "--runs=-1", "--runs=2x", "--runs=0"};
  ArgReader reader(args);
  for (int i = 0; i < 3; ++i) {
    reader.next();
    CHECK_FALSE(reader.count());
  }
  reader.next();
  CHECK(reader.count() == 0);
  CHECK(reader.done());
}

TEST_CASE("a port is a number from 1 to 65535") {
  const std::vector<std::string_view> args{"--port=1",     "--port=65535", "--port=0",
                                           "--port=65536", "--port=",      "--port=x"};
  ArgReader reader(args);
  reader.next();
  CHECK(reader.port() == 1);
  reader.next();
  CHECK(reader.port() == 65535);
  for (int i = 0; i < 4; ++i) {
    reader.next();
    CHECK_FALSE(reader.port());
  }
}

}  // namespace
}  // namespace maior
