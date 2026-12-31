#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace maior {

// Two-space pretty printer, or one line with no spaces. It doesn't check structure.
class JsonWriter {
 public:
  enum class Style { pretty, compact };

  explicit JsonWriter(Style style = Style::pretty) : style_(style) {}

  void begin_object();
  void end_object();
  void begin_array();
  void end_array();

  void string(std::string_view value);
  void integer(std::uint64_t value);
  void signed_integer(std::int64_t value);
  // NaN and infinity have no JSON form: both number writers give null for them.
  void number(double value);
  // Rounded to one decimal, and "12" rather than "12.0": for pixel values where size counts.
  void tenths(double value);
  void boolean(bool value);
  void null();

  // Object fields. Use key() separately when the value needs its own writer.
  void key(std::string_view name);
  void begin_object(std::string_view name) {
    key(name);
    begin_object();
  }
  void begin_array(std::string_view name) {
    key(name);
    begin_array();
  }
  void string(std::string_view name, std::string_view value) {
    key(name);
    string(value);
  }
  void integer(std::string_view name, std::uint64_t value) {
    key(name);
    integer(value);
  }
  void signed_integer(std::string_view name, std::int64_t value) {
    key(name);
    signed_integer(value);
  }
  void number(std::string_view name, double value) {
    key(name);
    number(value);
  }
  void tenths(std::string_view name, double value) {
    key(name);
    tenths(value);
  }
  void boolean(std::string_view name, bool value) {
    key(name);
    boolean(value);
  }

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
