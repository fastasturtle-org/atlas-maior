#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace maior {

// Two-space pretty printer, or one line with no spaces. It doesn't check structure: inside an
// object the caller puts a key() before every value.
class JsonWriter {
 public:
  enum class Style { pretty, compact };

  explicit JsonWriter(Style style = Style::pretty) : style_(style) {}

  void begin_object();
  void end_object();
  void begin_array();
  void end_array();

  void key(std::string_view name);
  void string(std::string_view value);
  void integer(std::uint64_t value);
  void signed_integer(std::int64_t value);
  // NaN and infinity have no JSON form: both number writers give null for them.
  void number(double value);
  // Rounded to one decimal, and "12" rather than "12.0": for pixel values where size counts.
  void tenths(double value);
  void boolean(bool value);
  void null();

  [[nodiscard]] const std::string& text() const { return out_; }

 private:
  void before_value();
  void open(char bracket);
  void close(char bracket);
  void newline();
  void append_quoted(std::string_view value);

  Style style_;
  std::string out_;
  std::vector<bool> has_items_;
  bool after_key_ = false;
};

}  // namespace maior
