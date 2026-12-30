#include "rules/template.h"

#include <algorithm>
#include <format>

#include "util/utf8.h"

namespace maior::rules {
namespace {

constexpr std::size_t kMaxPieces = 16;

bool name_char(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

bool valid_name(std::string_view name) {
  return !name.empty() && name.size() <= 32 && name[0] >= 'a' && name[0] <= 'z' &&
         std::ranges::all_of(name, name_char);
}

std::optional<PartClass> parse_class(std::string_view name) {
  if (name.empty() || name == "text") return PartClass::text;
  if (name == "letters") return PartClass::letters;
  if (name == "digits") return PartClass::digits;
  if (name == "version") return PartClass::version;
  if (name == "hex") return PartClass::hex;
  return std::nullopt;
}

bool digit(char c) { return c >= '0' && c <= '9'; }

bool fits(PartClass cls, char c, bool first) {
  switch (cls) {
    case PartClass::text:
      return true;
    case PartClass::letters:
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    case PartClass::digits:
      return digit(c);
    case PartClass::version:
      return digit(c) || (!first && c == '.');
    case PartClass::hex:
      return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  }
  return false;
}

// Each {..} of a text, with the literal runs between them.
std::expected<void, std::string> each_piece(std::string_view text, auto&& literal,
                                            auto&& placeholder) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < text.size();) {
    if (++count > kMaxPieces) return std::unexpected("has too many parts");
    if (text[i] == '}') return std::unexpected("has a '}' without '{'");
    if (text[i] != '{') {
      const std::size_t end = text.find_first_of("{}", i);
      literal(text.substr(i, end == std::string_view::npos ? text.size() - i : end - i));
      i = end == std::string_view::npos ? text.size() : end;
      continue;
    }
    const std::size_t close = text.find('}', i);
    if (close == std::string_view::npos) return std::unexpected("has a '{' without '}'");
    const std::string_view inner = text.substr(i + 1, close - i - 1);
    if (inner.find('{') != std::string_view::npos) return std::unexpected("has a '{' inside '{}'");
    if (auto done = placeholder(inner); !done) return done;
    i = close + 1;
  }
  return {};
}

}  // namespace

std::expected<std::vector<TemplatePiece>, std::string> parse_template(std::string_view text) {
  std::vector<TemplatePiece> pieces;
  auto done = each_piece(
      text, [&](std::string_view run) { pieces.push_back({std::string(run), false}); },
      [&](std::string_view name) -> std::expected<void, std::string> {
        if (!valid_name(name))
          return std::unexpected(std::format("has a bad placeholder '{{{}}}'", name));
        pieces.push_back({std::string(name), true});
        return {};
      });
  if (!done) return std::unexpected(done.error());
  return pieces;
}

std::expected<std::vector<SplitPiece>, std::string> parse_split(std::string_view text) {
  std::vector<SplitPiece> pieces;
  auto done = each_piece(
      text, [&](std::string_view run) { pieces.push_back({.text = std::string(run)}); },
      [&](std::string_view inner) -> std::expected<void, std::string> {
        const std::size_t colon = inner.find(':');
        const std::string_view name = inner.substr(0, colon);
        std::string_view cls = colon == std::string_view::npos ? "" : inner.substr(colon + 1);
        const bool optional = cls.ends_with('?');
        if (optional) cls.remove_suffix(1);
        const auto parsed = parse_class(cls);
        if (!valid_name(name) || !parsed) {
          return std::unexpected(std::format("has a bad part '{{{}}}'", inner));
        }
        pieces.push_back(
            {.text = std::string(name), .part = true, .cls = *parsed, .optional = optional});
        return {};
      });
  if (!done) return std::unexpected(done.error());
  return pieces;
}

std::optional<Parts> split_name(std::span<const SplitPiece> pieces, std::string_view name) {
  // Backtracking with a table of (piece, position) pairs that failed: at most pieces × length
  // tries, whatever the name.
  const std::size_t width = name.size() + 1;
  std::vector<bool> failed((pieces.size() + 1) * width, false);
  Parts values;
  const auto match = [&](this const auto& self, std::size_t p, std::size_t at) -> bool {
    if (p == pieces.size()) return at == name.size();
    if (failed[p * width + at]) return false;
    const SplitPiece& piece = pieces[p];
    if (!piece.part) {
      if (name.substr(at).starts_with(piece.text) && self(p + 1, at + piece.text.size())) {
        return true;
      }
    } else {
      std::size_t run = 0;
      while (at + run < name.size() && fits(piece.cls, name[at + run], run == 0)) ++run;
      const std::size_t least = piece.optional ? 0 : 1;
      for (std::size_t n = run + 1; n-- > least;) {
        if (self(p + 1, at + n)) {
          values[piece.text] = std::string(name.substr(at, n));
          return true;
        }
        if (n == 0) break;
      }
    }
    failed[p * width + at] = true;
    return false;
  };
  if (!match(0, 0)) return std::nullopt;
  return values;
}

std::optional<std::string> fill(std::span<const TemplatePiece> pieces, const Parts& values) {
  std::string text;
  for (const TemplatePiece& piece : pieces) {
    if (!piece.placeholder) {
      text += piece.text;
      continue;
    }
    const auto found = values.find(piece.text);
    if (found == values.end()) return std::nullopt;
    text += found->second;
  }
  std::string squeezed;
  for (const char c : text) {
    if (c != ' ' || (!squeezed.empty() && squeezed.back() != ' ')) squeezed += c;
  }
  while (squeezed.ends_with(' ')) squeezed.pop_back();
  if (squeezed.empty()) return std::nullopt;
  return squeezed;
}

std::string clean_fact(std::string_view text, std::size_t max_bytes) {
  const std::string valid = to_utf8_lossy(text);
  std::string out;
  for (std::size_t i = 0; i < valid.size();) {
    char32_t code = 0;
    const std::size_t length = decode_utf8(valid, i, code);
    if (!control_char(code) && !deceptive_char(code)) {
      if (out.size() + length > max_bytes) break;
      out.append(valid, i, length);
    }
    i += length;
  }
  return out;
}

std::string_view last_part(std::string_view path) {
  while (path.size() > 1 && path.ends_with('/')) path.remove_suffix(1);
  const std::size_t slash = path.rfind('/');
  return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

}  // namespace maior::rules
