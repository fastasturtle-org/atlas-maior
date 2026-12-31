#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace maior {

// File names are raw bytes but JSON needs UTF-8: bad sequences become U+FFFD.
[[nodiscard]] std::string to_utf8_lossy(std::string_view bytes);

// Offset of the first bad byte; size() if the text is clean.
[[nodiscard]] std::size_t invalid_utf8_offset(std::string_view bytes);

// The code point at i of valid UTF-8, and the length of its sequence.
[[nodiscard]] std::size_t decode_utf8(std::string_view text, std::size_t i, char32_t& code);

// Append a Unicode scalar value. Each parser decides how to handle invalid input.
void append_utf8(std::string& out, char32_t code);

// A control character (C0, DEL, C1)?
[[nodiscard]] bool control_char(char32_t code);

// A character that changes how a text reads without showing itself, or that passes for '/':
// direction marks, embeddings, overrides and isolates, zero-width characters, the soft hyphen,
// Hangul fillers, tag characters, line and paragraph separators, the BOM, slash look-alikes.
// Only a name with UTF-8 context on both sides can keep an emoji joiner. Without context
// the check remains strict, including for commands and confirmation dialogs.
[[nodiscard]] bool deceptive_char(char32_t code, std::string_view before = {},
                                  std::string_view after = {});

}  // namespace maior
