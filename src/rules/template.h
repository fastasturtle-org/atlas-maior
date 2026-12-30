#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace maior::rules {

// Literal text, or a {placeholder} of lower-case letters, digits and '_'.
struct TemplatePiece {
  std::string text;
  bool placeholder = false;
};

[[nodiscard]] std::expected<std::vector<TemplatePiece>, std::string> parse_template(
    std::string_view text);

enum class PartClass : std::uint8_t { text, letters, digits, version, hex };

// Literal text, or a part "{name}" / "{name:class}" / "{name:class?}" ('?': may be empty).
struct SplitPiece {
  std::string text;  // the literal, or the name of the part
  bool part = false;
  PartClass cls = PartClass::text;
  bool optional = false;
};

[[nodiscard]] std::expected<std::vector<SplitPiece>, std::string> parse_split(
    std::string_view text);

using Parts = std::map<std::string, std::string, std::less<>>;

// The parts of a whole name; nullopt when the pieces do not match all of it.
[[nodiscard]] std::optional<Parts> split_name(std::span<const SplitPiece> pieces,
                                              std::string_view name);

// The text with each placeholder replaced, runs of spaces made one, spaces at the ends cut;
// nullopt when a placeholder has no value or the text is empty.
[[nodiscard]] std::optional<std::string> fill(std::span<const TemplatePiece> pieces,
                                              const Parts& values);

// A text read from a file, for the page: valid UTF-8 (a bad byte becomes U+FFFD), no control or
// invisible characters, at most `max_bytes`, cut at a character boundary.
[[nodiscard]] std::string clean_fact(std::string_view text, std::size_t max_bytes = 200);

// The last part of a path, without slashes at its end; the text itself without a slash.
[[nodiscard]] std::string_view last_part(std::string_view path);

}  // namespace maior::rules
