#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace maior::api {

struct Request {
  std::string method;                                       // "GET", "POST", ...
  std::string path;                                         // without the query string
  std::vector<std::pair<std::string, std::string>> params;  // decoded, in order
  std::optional<std::string> host;
  std::optional<std::string> origin;
  std::optional<std::string> token;

  // The first value of a parameter.
  [[nodiscard]] std::optional<std::string_view> param(std::string_view name) const;
};

struct Response {
  int status = 200;
  std::string content_type;
  std::string body;
  std::vector<std::pair<std::string, std::string>> headers;
};

}  // namespace maior::api
