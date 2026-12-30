#pragma once

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>

#include "util/json_value.h"

namespace maior::test {

// The parsed body; REQUIREs valid JSON and shows the body when it is not.
[[nodiscard]] inline JsonValue json_of(std::string_view body) {
  auto value = parse_json(body);
  INFO(body);
  REQUIRE(value);
  return *std::move(value);
}

// For any response with a `body`: api::Response, httplib::Response.
template <class Response>
[[nodiscard]] JsonValue json(const Response& response) {
  return json_of(response.body);
}

// The "error" field of an error answer.
template <class Response>
[[nodiscard]] std::string error_code(const Response& response) {
  const JsonValue body = json(response);
  const JsonValue* error = body.find("error");
  INFO(response.body);
  REQUIRE(error);
  REQUIRE(error->string());
  return *error->string();
}

}  // namespace maior::test
