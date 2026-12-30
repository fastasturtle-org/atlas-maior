#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace maior {

// True if every byte is below 0x80.
[[nodiscard]] bool is_ascii(std::string_view bytes);

// Appends the search form of `text`: simple lower case, and every composed letter of U+0080..U+052F
// (Latin-1 Supplement, Latin Extended-A and B, Greek, Cyrillic) split into the base letter and
// its combining marks. So `É`, `é` and `e` + U+0301 have the same form. Bytes that are not valid
// UTF-8 are copied as they are. The table is made by tools/gen_fold_table.py.
void fold_append(std::string_view text, std::string& out);

// True if `text` starts with a combining mark of U+0300..U+036F (in UTF-8).
[[nodiscard]] inline bool starts_with_mark(std::string_view text) {
  if (text.size() < 2) return false;
  const auto lead = static_cast<unsigned char>(text[0]);
  const auto second = static_cast<unsigned char>(text[1]);
  if (lead == 0xCC) return second >= 0x80 && second <= 0xBF;
  return lead == 0xCD && second >= 0x80 && second <= 0xAF;
}

// Letters of a folded text: code points, combining marks not counted.
[[nodiscard]] std::size_t count_letters(std::string_view folded);

}  // namespace maior
