#include "rules/settings.h"

#include <algorithm>
#include <format>

namespace maior::rules {
namespace {

std::string quoted(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (byte < 0x20 || byte == 0x7f) {
      out += std::format("\\u{:04X}", byte);
    } else {
      out += c;
    }
  }
  out += '"';
  return out;
}

void write_list(std::string& out, std::string_view key, const std::vector<std::string>& values) {
  out += key;
  out += " = [";
  for (const std::string& value : values) out += "\n  " + quoted(value) + ",";
  out += values.empty() ? "]\n" : "\n]\n";
}

}  // namespace

std::string settings_text(const Settings& settings) {
  std::string out =
      "# Atlas Maior settings. The page rewrites this file when a setting changes; comments are "
      "lost.\n\n";
  write_list(out, "off", settings.off);
  if (!settings.last_scan) out += "\n[cache]\nlast_scan = false\n";
  return out;
}

bool set_off(Settings& settings, std::string_view rule, bool off) {
  const bool present = std::ranges::contains(settings.off, rule);
  if (present == off) return false;
  if (off) {
    settings.off.emplace_back(rule);
  } else {
    std::erase(settings.off, rule);
  }
  return true;
}

}  // namespace maior::rules
