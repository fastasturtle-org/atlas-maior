#include "util/json.h"

#include <cmath>
#include <format>
#include <iterator>

#include "util/utf8.h"

namespace maior {

void JsonWriter::begin_object() { open('{'); }
void JsonWriter::end_object() { close('}'); }
void JsonWriter::begin_array() { open('['); }
void JsonWriter::end_array() { close(']'); }

void JsonWriter::key(std::string_view name) {
  before_value();
  append_quoted(name);
  out_ += style_ == Style::pretty ? ": " : ":";
  after_key_ = true;
}

void JsonWriter::string(std::string_view value) {
  before_value();
  append_quoted(value);
}

void JsonWriter::integer(std::uint64_t value) {
  before_value();
  std::format_to(std::back_inserter(out_), "{}", value);
}

void JsonWriter::signed_integer(std::int64_t value) {
  before_value();
  std::format_to(std::back_inserter(out_), "{}", value);
}

void JsonWriter::tenths(double value) {
  before_value();
  if (!std::isfinite(value)) {
    out_ += "null";
    return;
  }
  const double rounded = std::round(value * 10.0) / 10.0;
  std::format_to(std::back_inserter(out_), "{}", rounded == 0.0 ? 0.0 : rounded);
}

void JsonWriter::number(double value) {
  before_value();
  if (!std::isfinite(value)) {
    out_ += "null";
    return;
  }
  const std::string text = std::format("{}", value);
  out_ += text;
  // Keep ".0" on whole numbers so a typed reader still sees a float.
  if (text.find_first_of(".en") == std::string::npos) out_ += ".0";
}

void JsonWriter::boolean(bool value) {
  before_value();
  out_ += value ? "true" : "false";
}

void JsonWriter::null() {
  before_value();
  out_ += "null";
}

void JsonWriter::before_value() {
  if (after_key_) {
    after_key_ = false;
    return;
  }
  if (has_items_.empty()) return;
  if (has_items_.back()) out_ += ',';
  has_items_.back() = true;
  newline();
}

void JsonWriter::open(char bracket) {
  before_value();
  out_ += bracket;
  has_items_.push_back(false);
}

void JsonWriter::close(char bracket) {
  const bool had_items = has_items_.back();
  has_items_.pop_back();
  if (had_items) newline();
  out_ += bracket;
}

void JsonWriter::newline() {
  if (style_ == Style::compact) return;
  out_ += '\n';
  out_.append(2 * has_items_.size(), ' ');
}

void JsonWriter::append_quoted(std::string_view value) {
  out_ += '"';
  // Almost every name is valid UTF-8: copy only the rare one that is not.
  std::string repaired;
  if (invalid_utf8_offset(value) != value.size()) {
    repaired = to_utf8_lossy(value);
    value = repaired;
  }
  for (const char c : value) {
    switch (c) {
      case '"':
        out_ += "\\\"";
        break;
      case '\\':
        out_ += "\\\\";
        break;
      case '\b':
        out_ += "\\b";
        break;
      case '\f':
        out_ += "\\f";
        break;
      case '\n':
        out_ += "\\n";
        break;
      case '\r':
        out_ += "\\r";
        break;
      case '\t':
        out_ += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          std::format_to(std::back_inserter(out_), "\\u{:04x}", static_cast<unsigned>(c));
        } else {
          out_ += c;
        }
    }
  }
  out_ += '"';
}

}  // namespace maior
