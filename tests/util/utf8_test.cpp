#include "util/utf8.h"

#include <catch2/catch_test_macros.hpp>

namespace maior {
namespace {

constexpr std::string_view kBad = "\xEF\xBF\xBD";

TEST_CASE("UTF-8 encodes scalar values at every width boundary") {
  for (const char32_t value :
       {0, 0x7F, 0x80, 0x7FF, 0x800, 0xD7FF, 0xE000, 0xFFFF, 0x10000, 0x10FFFF}) {
    std::string text = "prefix";
    append_utf8(text, value);
    CHECK(invalid_utf8_offset(text) == text.size());
    char32_t got = 0;
    CHECK(decode_utf8(text, 6, got) == text.size() - 6);
    CHECK(got == value);
  }
}

TEST_CASE("valid UTF-8 is not changed") {
  const std::string_view text = "plain \xC3\x9C\xD1\x84\xE6\x97\xA5\xF0\x9F\x8E\x89";
  CHECK(to_utf8_lossy(text) == text);
}

TEST_CASE("only a joiner within an emoji sequence is visible in a name") {
  constexpr char32_t joiner = 0x200D;
  CHECK_FALSE(deceptive_char(joiner, "file 👩", "👧.txt"));
  CHECK_FALSE(deceptive_char(joiner, "👩🏽", "💻"));
  CHECK_FALSE(deceptive_char(joiner, "❤\uFE0F", "🔥"));
  CHECK(deceptive_char(joiner));
  CHECK(deceptive_char(joiner, "a", "b"));
  CHECK(deceptive_char(joiner, "a", "💻"));
  CHECK(deceptive_char(joiner, "👩", "b"));
  CHECK(deceptive_char(joiner, "x🏽", "💻"));
  CHECK(deceptive_char(0x200B, "👩", "💻"));
}

TEST_CASE("each invalid byte becomes one replacement character") {
  CHECK(to_utf8_lossy("a\xFF"
                      "b") == std::string("a") + std::string(kBad) + "b");
  CHECK(to_utf8_lossy("\x80\x80") == std::string(kBad) + std::string(kBad));
}

TEST_CASE("a cut sequence becomes one replacement character") {
  CHECK(to_utf8_lossy("\xE6\x97") == kBad);
  CHECK(to_utf8_lossy("\xF0\x9F\x8E"
                      "x") == std::string(kBad) + "x");
}

TEST_CASE("overlong forms and surrogates are invalid") {
  CHECK(to_utf8_lossy("\xC0\xAF") == std::string(kBad) + std::string(kBad));
  CHECK(to_utf8_lossy("\xED\xA0\x80") == std::string(kBad) + std::string(kBad) + std::string(kBad));
}

TEST_CASE("the offset of the first invalid byte is found") {
  CHECK(invalid_utf8_offset("plain \xC3\xA9") == 8);
  CHECK(invalid_utf8_offset("ab\xFF"
                            "cd") == 2);
  CHECK(invalid_utf8_offset("ab\xE6\x97") == 2);
  CHECK(invalid_utf8_offset("") == 0);
}

}  // namespace
}  // namespace maior
