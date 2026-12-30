#include "util/fold.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

namespace maior {
namespace {

std::string folded(std::string_view text) {
  std::string out;
  fold_append(text, out);
  return out;
}

TEST_CASE("ASCII letters get lower case, other ASCII stays") {
  CHECK(folded("Foo-BAR_9.txt") == "foo-bar_9.txt");
  CHECK(folded("") == "");
}

TEST_CASE("Latin-1 and Latin Extended-A letters: lower case, split into letter and mark") {
  CHECK(folded("É") == "é");
  CHECK(folded("é") == "é");
  CHECK(folded("é") == "é");
  CHECK(folded("Üü") == "üü");
  CHECK(folded("İ") == "i̇");
  CHECK(folded("Łł") == "łł");  // no decomposition, only case
  CHECK(folded("ß") == "ß");
  CHECK(folded("µ") == "μ");
  CHECK(folded("ſ") == "ſ");  // no letter folds to ASCII, except as a base with a mark
}

TEST_CASE("Cyrillic letters") {
  CHECK(folded("Ии") == "ии");
  CHECK(folded("Й") == "й");
  CHECK(folded("й") == "й");
  CHECK(folded("й") == "й");
  CHECK(folded("Ёё") == "ёё");
  CHECK(folded("АБЯ") == "абя");
  CHECK(folded("Ѐ") == "ѐ");
  CHECK(folded("Ԑ") == "ԑ");    // the end of the range
  CHECK(folded("԰") == "԰");  // past it
}

TEST_CASE("Greek letters") {
  CHECK(folded("ΑΩ") == "αω");
  CHECK(folded("Σσς") == "σσσ");
  CHECK(folded("Ά") == "ά");
  CHECK(folded("ΐ") == "ΐ");
}

TEST_CASE("letters outside the table stay as they are") {
  CHECK(folded("中文") == "中文");
  CHECK(folded("ế") == "ế");
  CHECK(folded("\U0001F600") == "\U0001F600");
  CHECK(folded("×") == "×");
}

TEST_CASE("bad UTF-8 is copied byte by byte") {
  CHECK(folded("A\xFF"
               "B") ==
        "a\xFF"
        "b");
  CHECK(folded("\xC3") == "\xC3");  // lead byte at the end
  CHECK(folded("\xC3"
               "A") ==
        "\xC3"
        "a");                               // lead byte, no continuation
  CHECK(folded("\x80\x80") == "\x80\x80");  // stray continuation bytes
  CHECK(folded("\xC0\x80") == "\xC0\x80");  // overlong
  CHECK(folded("\xE2\x82") == "\xE2\x82");  // cut sequence
  CHECK(folded("\xD4\xB0") == "\xD4\xB0");  // U+0530 is out of the table
  CHECK(folded("\xC3\x89\xC3") == "é\xC3");
}

TEST_CASE("is_ascii looks at every byte") {
  CHECK(is_ascii(""));
  CHECK(is_ascii("plain"));
  CHECK(is_ascii("a name longer than eight bytes"));
  CHECK_FALSE(is_ascii("\xC3\xA9"));
  CHECK_FALSE(is_ascii("12345678\xC3"));
  CHECK_FALSE(
      is_ascii("\xFF"
               "1234567"));
  CHECK_FALSE(is_ascii("12345678901234567\x80"));
}

TEST_CASE("combining marks") {
  CHECK(starts_with_mark("́x"));
  CHECK(starts_with_mark("̀"));
  CHECK(starts_with_mark("ͯ"));
  CHECK_FALSE(starts_with_mark("Ͱ"));
  CHECK_FALSE(starts_with_mark("˿"));
  CHECK_FALSE(starts_with_mark("á"));
  CHECK_FALSE(starts_with_mark(""));
  CHECK_FALSE(starts_with_mark("\xCC"));
  CHECK(count_letters("été") == 3);
  CHECK(count_letters("й") == 1);
  CHECK(count_letters("") == 0);
}

}  // namespace
}  // namespace maior
