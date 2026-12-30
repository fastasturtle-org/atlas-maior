#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "util/parse_count.h"

namespace maior {

// Tiny getopt stand-in: "--name value", "--name=value" and positionals, in order. After "--"
// every argument is a positional, even one that starts with '-'.
class ArgReader {
 public:
  explicit ArgReader(std::span<const std::string_view> args) : args_(args) {}

  [[nodiscard]] bool done() const { return pos_ >= args_.size(); }

  // For "--name=value" returns "--name" and keeps the value for value(). Returns "--" itself
  // too; the caller skips it.
  std::string_view next() {
    std::string_view arg = args_[pos_++];
    inline_value_.reset();
    positional_ = options_ended_;
    if (options_ended_) return arg;
    if (arg == "--") {
      options_ended_ = true;
      return arg;
    }
    const std::size_t equals = arg.find('=');
    if (arg.starts_with("--") && equals != std::string_view::npos) {
      inline_value_ = arg.substr(equals + 1);
      arg = arg.substr(0, equals);
    }
    return arg;
  }

  // Lets the caller reject "--flag=x".
  [[nodiscard]] bool has_inline_value() const { return inline_value_.has_value(); }

  // The last argument came after "--".
  [[nodiscard]] bool positional() const { return positional_; }

  std::optional<std::string_view> value() {
    if (inline_value_) return std::exchange(inline_value_, std::nullopt);
    if (pos_ >= args_.size()) return std::nullopt;
    return args_[pos_++];
  }

  std::optional<std::size_t> count() {
    const auto text = value();
    return text ? parse_count(*text) : std::nullopt;
  }

  std::optional<std::uint16_t> port() {
    const auto number = count();
    if (!number || *number == 0 || *number > UINT16_MAX) return std::nullopt;
    return static_cast<std::uint16_t>(*number);
  }

 private:
  std::span<const std::string_view> args_;
  std::size_t pos_ = 0;
  std::optional<std::string_view> inline_value_;
  bool options_ended_ = false;
  bool positional_ = false;
};

}  // namespace maior
