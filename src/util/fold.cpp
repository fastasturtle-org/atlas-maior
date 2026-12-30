#include "util/fold.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace maior {
namespace {

struct FoldRow {
  std::uint16_t code_point;
  std::uint8_t size;
  std::array<std::uint8_t, 6> bytes;
};

#include "util/fold_table.inc"

static_assert(kFoldLongest == 6);

// Row number + 1 for each code point of the table range; 0: the letter is its own form.
constexpr std::array<std::uint16_t, kFoldLast - kFoldFirst + 1> kRowOf = [] {
  std::array<std::uint16_t, kFoldLast - kFoldFirst + 1> index{};
  for (std::size_t i = 0; i < std::size(kFoldRows); ++i) {
    index[kFoldRows[i].code_point - kFoldFirst] = static_cast<std::uint16_t>(i + 1);
  }
  return index;
}();

}  // namespace

bool is_ascii(std::string_view bytes) {
  const char* at = bytes.data();
  std::size_t left = bytes.size();
  while (left >= 8) {
    std::uint64_t word;
    std::memcpy(&word, at, 8);
    if ((word & 0x8080808080808080ULL) != 0) return false;
    at += 8;
    left -= 8;
  }
  std::uint8_t rest = 0;
  for (; left > 0; ++at, --left) rest |= static_cast<std::uint8_t>(*at);
  return rest < 0x80;
}

void fold_append(std::string_view text, std::string& out) {
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto byte = static_cast<unsigned char>(text[i]);
    if (byte < 0x80) {
      out += static_cast<char>(byte >= 'A' && byte <= 'Z' ? byte + ('a' - 'A') : byte);
      continue;
    }
    const bool two_bytes = byte >= 0xC2 && byte <= 0xD4 && i + 1 < text.size() &&
                           (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80;
    if (!two_bytes) {
      out += static_cast<char>(byte);
      continue;
    }
    const std::size_t code_point = (static_cast<std::size_t>(byte & 0x1F) << 6) |
                                   (static_cast<unsigned char>(text[i + 1]) & 0x3F);
    const std::uint16_t row =
        code_point <= kFoldLast ? kRowOf[code_point - kFoldFirst] : std::uint16_t{0};
    if (row != 0) {
      const FoldRow& found = kFoldRows[row - 1];
      out.append(reinterpret_cast<const char*>(found.bytes.data()), found.size);
    } else {
      out.append(text.substr(i, 2));
    }
    ++i;
  }
}

std::size_t count_letters(std::string_view folded) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < folded.size(); ++i) {
    if ((static_cast<unsigned char>(folded[i]) & 0xC0) == 0x80) continue;
    if (!starts_with_mark(folded.substr(i))) ++count;
  }
  return count;
}

}  // namespace maior
