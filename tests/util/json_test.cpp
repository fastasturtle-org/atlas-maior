#include "util/json.h"

#include <catch2/catch_test_macros.hpp>
#include <limits>

namespace maior {
namespace {

TEST_CASE("nested values are indented by two spaces") {
  JsonWriter w;
  w.begin_object();
  w.string("name", "big");
  w.integer("size", 301000);
  w.begin_array("items");
  w.begin_object();
  w.boolean("ok", true);
  w.key("none");
  w.null();
  w.end_object();
  w.end_array();
  w.begin_array("empty");
  w.end_array();
  w.end_object();
  CHECK(w.text() ==
        "{\n"
        "  \"name\": \"big\",\n"
        "  \"size\": 301000,\n"
        "  \"items\": [\n"
        "    {\n"
        "      \"ok\": true,\n"
        "      \"none\": null\n"
        "    }\n"
        "  ],\n"
        "  \"empty\": []\n"
        "}");
}

TEST_CASE("the compact style has no spaces or line breaks") {
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_object();
  w.key("a");
  w.begin_array();
  w.integer(1);
  w.signed_integer(-1);
  w.end_array();
  w.key("b");
  w.begin_object();
  w.end_object();
  w.end_object();
  CHECK(w.text() == R"({"a":[1,-1],"b":{}})");
}

TEST_CASE("named fields escape keys and keep the number format of each value") {
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_object();
  w.begin_object("a\"b");
  w.signed_integer("id", -1);
  w.number("ratio", 2);
  w.tenths("width", 2.26);
  w.end_object();
  w.string("label", "a\nb");
  w.end_object();
  constexpr auto expected = R"({"a\"b":{"id":-1,"ratio":2.0,"width":2.3},"label":"a\nb"})";
  CHECK(w.text() == expected);
}

TEST_CASE("tenths are rounded and have no trailing zero") {
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_array();
  w.tenths(12.0);
  w.tenths(0.25);
  w.tenths(1599.96);
  w.tenths(3.14159);
  w.tenths(-0.01);
  w.end_array();
  CHECK(w.text() == "[12,0.3,1600,3.1,0]");
}

TEST_CASE("an empty object stays on one line") {
  JsonWriter w;
  w.begin_object();
  w.end_object();
  CHECK(w.text() == "{}");
}

TEST_CASE("numbers keep a fraction") {
  JsonWriter w;
  w.begin_array();
  w.number(12.0);
  w.number(0.25);
  w.number(1234.5678);
  w.end_array();
  CHECK(w.text() == "[\n  12.0,\n  0.25,\n  1234.5678\n]");
}

TEST_CASE("a number without a JSON form is null") {
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_array();
  w.number(std::numeric_limits<double>::quiet_NaN());
  w.number(std::numeric_limits<double>::infinity());
  w.tenths(-std::numeric_limits<double>::infinity());
  w.end_array();
  CHECK(w.text() == "[null,null,null]");
}

TEST_CASE("strings are escaped") {
  JsonWriter w;
  w.string("a\"b\\c\nd\te\x01/f");
  // Not a raw string: MSVC reads \u in a raw string as a character name.
  CHECK(w.text() == "\"a\\\"b\\\\c\\nd\\te\\u0001/f\"");
}

TEST_CASE("invalid UTF-8 in a string is replaced") {
  JsonWriter w;
  w.string("caf\xC3\xA9 \xFF");
  CHECK(w.text() == "\"caf\xC3\xA9 \xEF\xBF\xBD\"");
}

}  // namespace
}  // namespace maior
