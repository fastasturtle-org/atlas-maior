#include "util/json_value.h"

#include <charconv>
#include <format>
#include <utility>

#include "util/json.h"
#include "util/parse_double.h"
#include "util/utf8.h"

namespace maior {
namespace {

using Result = std::expected<JsonValue, std::string>;

bool is_digit(char c) { return c >= '0' && c <= '9'; }

void append_utf8(std::string& out, std::uint32_t code) {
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

class Parser {
 public:
  explicit Parser(std::string_view text) : text_(text) {}

  Result parse_document() {
    pos_ = invalid_utf8_offset(text_);
    if (pos_ != text_.size()) return fail("invalid UTF-8");
    pos_ = 0;
    auto value = parse_value(0);
    if (!value) return value;
    skip_space();
    if (pos_ != text_.size()) return fail("trailing data after the JSON value");
    return value;
  }

 private:
  [[nodiscard]] std::unexpected<std::string> fail(std::string_view what) const {
    std::size_t line = 1;
    std::size_t column = 1;
    for (std::size_t i = 0; i < pos_ && i < text_.size(); ++i) {
      if (text_[i] == '\n') {
        ++line;
        column = 1;
      } else {
        ++column;
      }
    }
    return std::unexpected(std::format("{} at line {} column {}", what, line, column));
  }

  [[nodiscard]] bool at_end() const { return pos_ >= text_.size(); }
  [[nodiscard]] char peek() const { return text_[pos_]; }

  void skip_space() {
    while (!at_end() && (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r')) {
      ++pos_;
    }
  }

  bool consume(std::string_view word) {
    if (!text_.substr(pos_).starts_with(word)) return false;
    pos_ += word.size();
    return true;
  }

  Result parse_value(std::size_t depth) {
    skip_space();
    if (at_end()) return fail("unexpected end of input");
    const char c = peek();
    if (c == '{') return parse_object(depth + 1);
    if (c == '[') return parse_array(depth + 1);
    if (c == '"') {
      auto text = parse_string();
      if (!text) return std::unexpected(std::move(text.error()));
      return JsonValue{std::move(*text)};
    }
    if (c == '-' || is_digit(c)) return parse_number();
    if (consume("true")) return JsonValue{true};
    if (consume("false")) return JsonValue{false};
    if (consume("null")) return JsonValue{nullptr};
    return fail("expected a JSON value");
  }

  Result parse_object(std::size_t depth) {
    if (depth > kMaxJsonDepth) return fail("too deep nesting");
    ++pos_;
    JsonValue::Object members;
    skip_space();
    if (consume("}")) return JsonValue{std::move(members)};
    while (true) {
      skip_space();
      if (at_end() || peek() != '"') return fail("expected a key");
      const std::size_t key_pos = pos_;
      auto key = parse_string();
      if (!key) return std::unexpected(std::move(key.error()));
      for (const JsonMember& member : members) {
        if (member.key == *key) {
          pos_ = key_pos;
          return fail(std::format("duplicate key \"{}\"", *key));
        }
      }
      skip_space();
      if (!consume(":")) return fail("expected ':'");
      auto value = parse_value(depth);
      if (!value) return value;
      members.push_back({std::move(*key), std::move(*value)});
      skip_space();
      if (consume(",")) continue;
      if (consume("}")) return JsonValue{std::move(members)};
      return fail("expected ',' or '}'");
    }
  }

  Result parse_array(std::size_t depth) {
    if (depth > kMaxJsonDepth) return fail("too deep nesting");
    ++pos_;
    JsonValue::Array items;
    skip_space();
    if (consume("]")) return JsonValue{std::move(items)};
    while (true) {
      auto value = parse_value(depth);
      if (!value) return value;
      items.push_back(std::move(*value));
      skip_space();
      if (consume(",")) continue;
      if (consume("]")) return JsonValue{std::move(items)};
      return fail("expected ',' or ']'");
    }
  }

  Result parse_number() {
    const std::size_t start = pos_;
    bool whole = true;
    consume("-");
    if (consume("0")) {
      if (!at_end() && is_digit(peek())) return fail("leading zero in a number");
    } else if (!digits()) {
      return fail("expected a digit");
    }
    if (consume(".")) {
      whole = false;
      if (!digits()) return fail("expected a digit after '.'");
    }
    if (consume("e") || consume("E")) {
      whole = false;
      if (!consume("+")) consume("-");
      if (!digits()) return fail("expected a digit in the exponent");
    }
    const std::string_view text = text_.substr(start, pos_ - start);
    const auto value = parse_double(text);
    if (!value) {
      pos_ = start;
      return fail("number out of range");
    }
    JsonNumber number;
    number.value = *value;
    std::uint64_t count = 0;
    if (whole && !text.starts_with('-')) {
      const auto result = std::from_chars(text.data(), text.data() + text.size(), count);
      if (result.ec == std::errc{}) number.count = count;
    }
    return JsonValue{number};
  }

  bool digits() {
    const std::size_t start = pos_;
    while (!at_end() && is_digit(peek())) ++pos_;
    return pos_ > start;
  }

  std::expected<std::string, std::string> parse_string() {
    ++pos_;
    std::string out;
    while (true) {
      if (at_end()) return fail("unterminated string");
      const char c = peek();
      if (c == '"') {
        ++pos_;
        return out;
      }
      if (static_cast<unsigned char>(c) < 0x20) return fail("control character in a string");
      if (c != '\\') {
        out += c;
        ++pos_;
        continue;
      }
      ++pos_;
      if (at_end()) return fail("unterminated string");
      const char escape = peek();
      ++pos_;
      switch (escape) {
        case '"':
        case '\\':
        case '/':
          out += escape;
          break;
        case 'b':
          out += '\b';
          break;
        case 'f':
          out += '\f';
          break;
        case 'n':
          out += '\n';
          break;
        case 'r':
          out += '\r';
          break;
        case 't':
          out += '\t';
          break;
        case 'u': {
          const auto code = parse_code_point();
          if (!code) return std::unexpected(code.error());
          append_utf8(out, *code);
          break;
        }
        default:
          --pos_;
          return fail("invalid escape");
      }
    }
  }

  std::expected<std::uint32_t, std::string> hex4() {
    if (text_.size() - pos_ < 4) return fail("expected four hex digits");
    std::uint32_t value = 0;
    const char* first = text_.data() + pos_;
    const auto [end, error] = std::from_chars(first, first + 4, value, 16);
    if (error != std::errc{} || end != first + 4) return fail("expected four hex digits");
    pos_ += 4;
    return value;
  }

  std::expected<std::uint32_t, std::string> parse_code_point() {
    const auto high = hex4();
    if (!high) return high;
    if (*high >= 0xDC00 && *high <= 0xDFFF) return fail("lone low surrogate");
    if (*high < 0xD800 || *high > 0xDBFF) return high;
    if (!consume("\\u")) return fail("lone high surrogate");
    const auto low = hex4();
    if (!low) return low;
    if (*low < 0xDC00 || *low > 0xDFFF) return fail("lone high surrogate");
    return 0x10000 + ((*high - 0xD800) << 10) + (*low - 0xDC00);
  }

  std::string_view text_;
  std::size_t pos_ = 0;
};

}  // namespace

const JsonValue* JsonValue::find(std::string_view key) const {
  const Object* members = object();
  if (members == nullptr) return nullptr;
  for (const JsonMember& member : *members) {
    if (member.key == key) return &member.value;
  }
  return nullptr;
}

const JsonValue* JsonFields::get(std::string_view key) {
  const JsonValue* member = value_ != nullptr ? value_->find(key) : nullptr;
  if (member == nullptr) ok_ = false;
  return member;
}

const JsonValue* JsonFields::optional(std::string_view key) const {
  const JsonValue* member = value_ != nullptr ? value_->find(key) : nullptr;
  return member == nullptr || member->is_null() ? nullptr : member;
}

std::uint64_t JsonFields::count(std::string_view key) {
  const JsonValue* member = get(key);
  const JsonNumber* value = member != nullptr ? member->number() : nullptr;
  if (value != nullptr && value->count) return *value->count;
  ok_ = false;
  return 0;
}

double JsonFields::number(std::string_view key) {
  const JsonValue* member = get(key);
  const JsonNumber* value = member != nullptr ? member->number() : nullptr;
  if (value != nullptr) return value->value;
  ok_ = false;
  return 0;
}

std::string JsonFields::text(std::string_view key) {
  const JsonValue* member = get(key);
  const std::string* value = member != nullptr ? member->string() : nullptr;
  if (value != nullptr) return *value;
  ok_ = false;
  return {};
}

bool JsonFields::boolean(std::string_view key) {
  const JsonValue* member = get(key);
  const bool* value = member != nullptr ? member->boolean() : nullptr;
  if (value != nullptr) return *value;
  ok_ = false;
  return false;
}

std::expected<JsonValue, std::string> parse_json(std::string_view text) {
  return Parser(text).parse_document();
}

void write_json(JsonWriter& writer, const JsonValue& value) {
  if (value.is_null()) {
    writer.null();
  } else if (const bool* flag = value.boolean()) {
    writer.boolean(*flag);
  } else if (const JsonNumber* number = value.number()) {
    constexpr double kExact = 9007199254740992.0;  // 2^53
    if (number->count) {
      writer.integer(*number->count);
    } else if (std::trunc(number->value) == number->value && std::abs(number->value) <= kExact) {
      writer.signed_integer(static_cast<std::int64_t>(number->value));
    } else {
      writer.number(number->value);
    }
  } else if (const std::string* text = value.string()) {
    writer.string(*text);
  } else if (const JsonValue::Array* array = value.array()) {
    writer.begin_array();
    for (const JsonValue& item : *array) write_json(writer, item);
    writer.end_array();
  } else if (const JsonValue::Object* object = value.object()) {
    writer.begin_object();
    for (const JsonMember& member : *object) {
      writer.key(member.key);
      write_json(writer, member.value);
    }
    writer.end_object();
  }
}

}  // namespace maior
