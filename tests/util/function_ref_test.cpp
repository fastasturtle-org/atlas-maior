#include "util/function_ref.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

namespace maior {
namespace {

int apply(FunctionRef<int(int)> function, int value) { return function(value); }

TEST_CASE("a function reference calls the lambda it refers to") {
  int calls = 0;
  const auto twice = [&](int value) {
    ++calls;
    return value * 2;
  };
  CHECK(apply(twice, 4) == 8);
  CHECK(apply([](int value) { return value + 1; }, 4) == 5);
  CHECK(calls == 1);
}

TEST_CASE("a function reference passes arguments by reference") {
  std::string text;
  const FunctionRef<void(std::string&)> append = [](std::string& out) { out += "x"; };
  append(text);
  append(text);
  CHECK(text == "xx");
}

}  // namespace
}  // namespace maior
