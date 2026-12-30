#include "util/json_value.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <limits>
#include <string>

#include "util/json.h"

namespace maior {
namespace {

using Catch::Matchers::ContainsSubstring;

std::string error_of(std::string_view text) {
  const auto value = parse_json(text);
  REQUIRE_FALSE(value);
  return value.error();
}

TEST_CASE("each kind of value is read") {
  const auto value = parse_json(
      R"( {"a": [1, -2.5, 3e2, true, false, null], "b": {"c": "x"}, "d": 18446744073709551615} )");
  REQUIRE(value);
  const auto* items = value->find("a")->array();
  REQUIRE(items);
  REQUIRE(items->size() == 6);
  CHECK((*items)[0].number()->count == 1);
  CHECK((*items)[1].number()->value == -2.5);
  CHECK_FALSE((*items)[1].number()->count);
  CHECK((*items)[2].number()->value == 300);
  CHECK_FALSE((*items)[2].number()->count);
  CHECK(*(*items)[3].boolean());
  CHECK_FALSE(*(*items)[4].boolean());
  CHECK((*items)[5].is_null());
  CHECK(*value->find("b")->find("c")->string() == "x");
  CHECK(value->find("d")->number()->count == 18446744073709551615u);
  CHECK(value->find("e") == nullptr);
}

TEST_CASE("JSON keeps representable subnormals and rejects underflow to zero") {
  const auto tiny = parse_json("5e-324");
  REQUIRE(tiny);
  CHECK(tiny->number()->value == std::numeric_limits<double>::denorm_min());
  CHECK_FALSE(parse_json("1e-400"));
  CHECK(parse_json("0e-400"));
}

TEST_CASE("escapes are decoded") {
  const auto value = parse_json(R"("q\" s\\ \/ \b\f\n\r\t \u00e9 \ud83d\ude00 \u0000")");
  REQUIRE(value);
  using namespace std::string_literals;
  CHECK(*value->string() == "q\" s\\ / \b\f\n\r\t \xC3\xA9 \xF0\x9F\x98\x80 \0"s);
}

TEST_CASE("the output of the writer is read back") {
  JsonWriter writer;
  writer.begin_object();
  writer.key("name\x01");
  writer.string("tab\there");
  writer.key("size");
  writer.number(1.5);
  writer.end_object();
  const auto value = parse_json(writer.text());
  REQUIRE(value);
  CHECK(*value->find("name\x01")->string() == "tab\there");
  CHECK(value->find("size")->number()->value == 1.5);
}

TEST_CASE("trailing data is an error") {
  CHECK_THAT(error_of(R"({"a": 1} x)"),
             ContainsSubstring("trailing data after the JSON value at line 1 column 10"));
  CHECK_THAT(error_of("1 2"), ContainsSubstring("trailing data"));
  CHECK(parse_json(" {} \n"));
}

TEST_CASE("a duplicate key is an error") {
  CHECK_THAT(error_of(R"({"op": "probe", "op": "scan"})"),
             ContainsSubstring("duplicate key \"op\" at line 1 column 17"));
  CHECK(parse_json(R"({"a": {"op": 1}, "op": 2})"));
}

TEST_CASE("nesting above the limit is an error") {
  const std::string deep_ok = std::string(kMaxJsonDepth, '[') + std::string(kMaxJsonDepth, ']');
  CHECK(parse_json(deep_ok));
  const std::string deep =
      std::string(kMaxJsonDepth + 1, '[') + std::string(kMaxJsonDepth + 1, ']');
  CHECK_THAT(error_of(deep), ContainsSubstring("too deep"));
  CHECK_THAT(error_of(std::string(100000, '[')), ContainsSubstring("too deep"));
}

TEST_CASE("text outside the grammar is an error") {
  for (const std::string_view bad : {"",
                                     " ",
                                     "{",
                                     "[1,]",
                                     "{\"a\":1,}",
                                     "{a:1}",
                                     "'a'",
                                     "01",
                                     "-",
                                     "1.",
                                     ".5",
                                     "1e",
                                     "+1",
                                     "0x10",
                                     "NaN",
                                     "tru",
                                     "nul",
                                     "\"a",
                                     "\"\\x\"",
                                     "\"\\u12\"",
                                     "\"\\ud800\"",
                                     "\"\\udc00\"",
                                     "\"tab\there\"",
                                     "1e400",
                                     "[1 2]",
                                     "{\"a\" 1}"}) {
    INFO(bad);
    CHECK_FALSE(parse_json(bad));
  }
}

TEST_CASE("invalid UTF-8 is an error") {
  CHECK_THAT(error_of("\"a\xC3(\""), ContainsSubstring("invalid UTF-8 at line 1 column 3"));
  CHECK_THAT(error_of("\"\xED\xA0\x80\""), ContainsSubstring("invalid UTF-8"));
}

TEST_CASE("the error names the line and column") {
  CHECK_THAT(error_of("{\n  \"a\": tru\n}"), ContainsSubstring("at line 2 column 8"));
}

TEST_CASE("fields of an object are read by type") {
  const auto value = parse_json(R"({"n": 3, "x": 1.5, "s": "t", "b": true, "z": null})");
  REQUIRE(value);
  JsonFields fields(&*value);
  CHECK(fields.count("n") == 3);
  CHECK(fields.number("x") == 1.5);
  CHECK(fields.text("s") == "t");
  CHECK(fields.boolean("b"));
  CHECK(fields.optional("z") == nullptr);
  CHECK(fields.optional("missing") == nullptr);
  CHECK(fields.ok());
  CHECK(fields.count("x") == 0);
  CHECK_FALSE(fields.ok());

  JsonFields missing(&*value);
  CHECK(missing.text("missing").empty());
  CHECK_FALSE(missing.ok());
  CHECK_FALSE(JsonFields(value->find("n")).ok());
  CHECK_FALSE(JsonFields(nullptr).ok());
}

}  // namespace
}  // namespace maior
