#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace maior::rules {

// `*` is any run of bytes, `?` one byte; the rest compare byte by byte.
[[nodiscard]] bool glob_match(std::string_view pattern, std::string_view name);
[[nodiscard]] bool has_wildcard(std::string_view pattern);

// A name glob for a part of a path; "**" alone is any number of folders.
struct PathPart {
  enum class Type : std::uint8_t { literal, glob, any_folders };
  Type type = Type::literal;
  std::string text;
};

struct PathPattern {
  std::vector<PathPart> parts;  // from below "/"
  bool literal = true;          // no wildcard at all
  bool windows_case = false;    // only the Windows built-in paths

  [[nodiscard]] bool matches(std::string_view path) const;
};

// "~" or "~/..." takes the home folder. The pattern must be absolute after that, with no empty,
// "." or ".." part, and "**" not as the first part.
[[nodiscard]] std::expected<PathPattern, std::string> compile_path(std::string_view text,
                                                                   std::string_view home);
// The checks of compile_path without a home: for the loader.
[[nodiscard]] std::expected<void, std::string> check_path(std::string_view text);

// The parts of an absolute path below "/".
[[nodiscard]] std::vector<std::string_view> path_parts(std::string_view path);

}  // namespace maior::rules
