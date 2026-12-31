#include "util/utf8.h"

#include <algorithm>
#include <cstddef>
#include <iterator>

namespace maior {

void append_utf8(std::string& out, char32_t code) {
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xC0 | (code >> 6));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18));
    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
}

std::size_t decode_utf8(std::string_view text, std::size_t i, char32_t& code) {
  const auto lead = static_cast<unsigned char>(text[i]);
  const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
  code = length == 1 ? lead : lead & (0x7F >> length);
  for (std::size_t k = 1; k < length && i + k < text.size(); ++k) {
    code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
  }
  return length;
}

bool control_char(char32_t code) { return code < 0x20 || (code >= 0x7F && code < 0xA0); }

namespace {

struct Range {
  char32_t first;
  char32_t last;
};

#include "util/emoji_table.inc"

bool pictograph(char32_t code) {
  const auto it = std::ranges::lower_bound(kPictographs, code, {}, &Range::last);
  return it != std::end(kPictographs) && it->first <= code;
}

char32_t pop_last(std::string_view& text) {
  if (text.empty()) return 0;
  std::size_t i = text.size() - 1;
  while (i > 0 && (text[i] & 0xC0) == 0x80) --i;
  char32_t code = 0;
  (void)decode_utf8(text, i, code);
  text = text.substr(0, i);
  return code;
}

bool emoji_pair(std::string_view before, std::string_view after) {
  if (before.empty() || after.empty()) return false;
  char32_t left = pop_last(before);
  if (left >= 0x1F3FB && left <= 0x1F3FF) left = pop_last(before);
  if (left == 0xFE0F) left = pop_last(before);
  char32_t right = 0;
  (void)decode_utf8(after, 0, right);
  return pictograph(left) && pictograph(right);
}

}  // namespace

bool deceptive_char(char32_t code, std::string_view before, std::string_view after) {
  if (code == 0x200D) return !emoji_pair(before, after);
  switch (code) {
    case 0x00AD:  // soft hyphen
    case 0x034F:  // combining grapheme joiner
    case 0x061C:  // Arabic letter mark
    case 0x115F:  // Hangul fillers
    case 0x1160:
    case 0x180E:  // Mongolian vowel separator
    case 0x2044:  // fraction slash
    case 0x2215:  // division slash
    case 0x2571:  // box drawings diagonal
    case 0x29F8:  // big solidus
    case 0x3164:  // Hangul filler
    case 0xFEFF:  // BOM, zero-width no-break space
    case 0xFF0F:  // fullwidth solidus
    case 0xFFA0:  // halfwidth Hangul filler
      return true;
    default:
      break;
  }
  if (code >= 0x200B && code <= 0x200F) return true;  // zero-width, direction marks
  if (code >= 0x2028 && code <= 0x202E) return true;  // separators, embeddings, overrides
  if (code >= 0x2060 && code <= 0x206F) return true;  // word joiner, invisible operators, isolates
  if (code >= 0xFFF9 && code <= 0xFFFB) return true;  // interlinear annotation
  if (code >= 0xE0000 && code <= 0xE007F) return true;  // tag characters
  return false;
}

namespace {

constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

struct SequenceRule {
  std::size_t length = 0;
  unsigned char second_min = 0x80;
  unsigned char second_max = 0xBF;
};

// Second-byte ranges from Unicode table 3-7; they rule out overlongs, surrogates and anything
// past U+10FFFF.
SequenceRule rule_for(unsigned char lead) {
  if (lead >= 0xC2 && lead <= 0xDF) return {2};
  if (lead == 0xE0) return {3, 0xA0, 0xBF};
  if (lead == 0xED) return {3, 0x80, 0x9F};
  if (lead >= 0xE1 && lead <= 0xEF) return {3};
  if (lead == 0xF0) return {4, 0x90, 0xBF};
  if (lead >= 0xF1 && lead <= 0xF3) return {4};
  if (lead == 0xF4) return {4, 0x80, 0x8F};
  return {};
}

struct Sequence {
  std::size_t valid = 0;  // bad sequence: its maximal subpart (0 for a bad lead byte)
  bool complete = false;
};

Sequence read_sequence(std::string_view rest) {
  const auto lead = static_cast<unsigned char>(rest[0]);
  if (lead < 0x80) return {1, true};
  const SequenceRule rule = rule_for(lead);
  if (rule.length == 0) return {};
  std::size_t valid = 1;
  while (valid < rule.length && valid < rest.size()) {
    const auto byte = static_cast<unsigned char>(rest[valid]);
    const bool second = valid == 1;
    const unsigned char min = second ? rule.second_min : 0x80;
    const unsigned char max = second ? rule.second_max : 0xBF;
    if (byte < min || byte > max) break;
    ++valid;
  }
  return {valid, valid == rule.length};
}

}  // namespace

std::string to_utf8_lossy(std::string_view bytes) {
  std::string out;
  out.reserve(bytes.size());
  std::size_t pos = 0;
  while (pos < bytes.size()) {
    const Sequence sequence = read_sequence(bytes.substr(pos));
    if (sequence.complete) {
      out.append(bytes.substr(pos, sequence.valid));
      pos += sequence.valid;
    } else {
      out.append(kReplacement);
      pos += sequence.valid == 0 ? 1 : sequence.valid;
    }
  }
  return out;
}

std::size_t invalid_utf8_offset(std::string_view bytes) {
  std::size_t pos = 0;
  while (pos < bytes.size()) {
    const Sequence sequence = read_sequence(bytes.substr(pos));
    if (!sequence.complete) return pos;
    pos += sequence.valid;
  }
  return bytes.size();
}

}  // namespace maior
