#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace maior {

inline constexpr std::size_t kMaxJsonDepth = 64;

struct JsonNumber {
  double value = 0;
  // Only for a plain non-negative integer literal: exact up to 2^64 - 1, unlike a double.
  std::optional<std::uint64_t> count;
};

struct JsonMember;

struct JsonValue {
  using Array = std::vector<JsonValue>;
  using Object = std::vector<JsonMember>;

  std::variant<std::nullptr_t, bool, JsonNumber, std::string, Array, Object> data;

  [[nodiscard]] bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
  [[nodiscard]] const bool* boolean() const { return std::get_if<bool>(&data); }
  [[nodiscard]] const JsonNumber* number() const { return std::get_if<JsonNumber>(&data); }
  [[nodiscard]] const std::string* string() const { return std::get_if<std::string>(&data); }
  [[nodiscard]] const Array* array() const { return std::get_if<Array>(&data); }
  [[nodiscard]] const Object* object() const { return std::get_if<Object>(&data); }

  [[nodiscard]] const JsonValue* find(std::string_view key) const;
};

struct JsonMember {
  std::string key;
  JsonValue value;
};

// Typed access to object members. A missing or mistyped member returns a default and clears
// ok(), so the caller checks once at the end instead of after every field.
class JsonFields {
 public:
  explicit JsonFields(const JsonValue* value)
      : value_(value), ok_(value != nullptr && value->object() != nullptr) {}

  [[nodiscard]] bool ok() const { return ok_; }

  [[nodiscard]] const JsonValue* get(std::string_view key);
  // Missing or null gives nullptr; ok() stays true.
  [[nodiscard]] const JsonValue* optional(std::string_view key) const;

  [[nodiscard]] std::uint64_t count(std::string_view key);
  [[nodiscard]] double number(std::string_view key);
  [[nodiscard]] std::string text(std::string_view key);
  [[nodiscard]] bool boolean(std::string_view key);

 private:
  const JsonValue* value_;
  bool ok_;
};

class JsonWriter;

// The value again as JSON text: a whole number as an integer, keys in their order.
void write_json(JsonWriter& writer, const JsonValue& value);

// Strict RFC 8259, and on top of that duplicate keys, nesting past kMaxJsonDepth and trailing
// data are errors. Runner requests come from outside, so leniency isn't welcome here.
[[nodiscard]] std::expected<JsonValue, std::string> parse_json(std::string_view text);

}  // namespace maior
