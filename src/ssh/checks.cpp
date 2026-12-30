#include "ssh/checks.h"

#include <algorithm>
#include <cstdint>
#include <format>

#include "util/utf8.h"

namespace maior::ssh {
namespace {

bool host_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
         c == '_' || c == ':' || c == '@' || c == '-';
}

bool hex_digit(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

std::uint64_t fnv1a(std::uint64_t hash, std::string_view bytes) {
  for (const char c : bytes) {
    hash ^= static_cast<unsigned char>(c);
    hash *= kFnvPrime;
  }
  return hash;
}

}  // namespace

bool valid_host(std::string_view host) {
  return !host.empty() && host.size() <= 255 && !host.starts_with('-') &&
         std::ranges::all_of(host, host_char) && std::ranges::count(host, '@') <= 1;
}

bool valid_remote_path(std::string_view path) {
  if (path.size() > 4096) return false;
  if (path != "~" && !path.starts_with("~/") && !path.starts_with('/')) return false;
  const std::string text = to_utf8_lossy(path);
  for (std::size_t i = 0; i < text.size();) {
    char32_t code = 0;
    const std::size_t size = decode_utf8(text, i, code);
    if (code == 0 || control_char(code)) return false;
    i += size;
  }
  return true;
}

std::string tree_id(std::string_view host, std::string_view path) {
  std::uint64_t hash = fnv1a(kFnvOffset, host);
  hash = fnv1a(hash, std::string_view("\0", 1));
  hash = fnv1a(hash, path);
  return std::format("h-{:010x}", hash >> 24);
}

bool valid_tree_id(std::string_view id) {
  return id.size() == 12 && id.starts_with("h-") && std::ranges::all_of(id.substr(2), hex_digit);
}

}  // namespace maior::ssh
