#include "rules/pattern.h"

#include <catch2/catch_test_macros.hpp>

namespace maior::rules {
namespace {

TEST_CASE("glob_match takes star and question mark", "[rules]") {
  CHECK(glob_match("*.log", "a.log"));
  CHECK(glob_match("*.log", ".log"));
  CHECK_FALSE(glob_match("*.log", "a.log.1"));
  CHECK(glob_match("build.gradle*", "build.gradle.kts"));
  CHECK(glob_match("a?c", "abc"));
  CHECK_FALSE(glob_match("a?c", "ac"));
  CHECK(glob_match("*20??.*", "IntelliJIdea2025.3"));
  CHECK_FALSE(glob_match("*20??.*", "Toolbox"));
  CHECK(glob_match("*", ""));
  CHECK(glob_match("a*b*c", "aXbYbZc"));
  CHECK(glob_match("a**b*?", "abx"));
  CHECK_FALSE(glob_match("?", "\xc3\xa9"));  // ? matches one byte.
  CHECK(glob_match("??", "\xc3\xa9"));
  CHECK_FALSE(glob_match("A*", "ab"));
}

TEST_CASE("compile_path expands the home and refuses bad paths", "[rules]") {
  const auto pattern = compile_path("~/Library/Caches/*", "/Users/me");
  REQUIRE(pattern);
  CHECK(pattern->parts.size() == 5);
  CHECK_FALSE(pattern->literal);
  CHECK(pattern->matches("/Users/me/Library/Caches/x"));
  CHECK_FALSE(pattern->matches("/Users/me/Library/Caches"));
  CHECK_FALSE(pattern->matches("/Users/me/Library/Caches/x/y"));
  CHECK(compile_path("/a/b", "")->literal);
  CHECK_FALSE(compile_path("a/b", "/h"));
  CHECK_FALSE(compile_path("/a/../b", "/h"));
  CHECK_FALSE(compile_path("/a//b", "/h"));
  CHECK_FALSE(compile_path("/**/x", "/h"));
  CHECK_FALSE(compile_path("/a/x**", "/h"));
  CHECK_FALSE(compile_path("~/x", ""));
}

TEST_CASE("a double star part is any number of folders", "[rules]") {
  const auto pattern = compile_path("/a/**/c", "");
  REQUIRE(pattern);
  CHECK(pattern->matches("/a/c"));
  CHECK(pattern->matches("/a/b/c"));
  CHECK(pattern->matches("/a/b/b/c"));
  CHECK_FALSE(pattern->matches("/a/b/d"));
  const auto tail = compile_path("/a/**", "");
  CHECK(tail->matches("/a"));
  CHECK(tail->matches("/a/b/c"));
  CHECK_FALSE(tail->matches("/b"));
}

}  // namespace
}  // namespace maior::rules
