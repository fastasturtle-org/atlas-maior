#include "api/static_files.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string>

namespace maior::api {
namespace {

struct Type {
  std::string_view extension;
  std::string_view content_type;
};

constexpr std::array kTypes{
    Type{".html", "text/html; charset=utf-8"},
    Type{".js", "text/javascript; charset=utf-8"},
    Type{".mjs", "text/javascript; charset=utf-8"},
    Type{".css", "text/css; charset=utf-8"},
    Type{".json", "application/json"},
    Type{".map", "application/json"},
    Type{".svg", "image/svg+xml"},
    Type{".png", "image/png"},
    Type{".ico", "image/x-icon"},
    Type{".woff2", "font/woff2"},
    Type{".txt", "text/plain; charset=utf-8"},
};

}  // namespace

std::string build_id(std::span<const Asset> assets) {
  std::uint64_t hash = 14695981039346656037ULL;
  const auto mix = [&hash](std::string_view bytes) {
    for (const char c : bytes) {
      hash ^= static_cast<unsigned char>(c);
      hash *= 1099511628211ULL;
    }
    hash ^= 0xff;  // a byte that no text path has, so that the parts cannot run together
    hash *= 1099511628211ULL;
  };
  for (const Asset& asset : assets) {
    mix(asset.path);
    mix(asset.bytes);
  }
  return std::format("{:016x}", hash);
}

std::string_view content_type(std::string_view path) {
  for (const Type& type : kTypes) {
    if (path.ends_with(type.extension)) return type.content_type;
  }
  return "application/octet-stream";
}

std::optional<Response> static_file(std::span<const Asset> assets, std::string_view url_path) {
  if (!url_path.starts_with('/')) return std::nullopt;
  const std::string_view path = url_path == "/" ? "index.html" : url_path.substr(1);
  const auto found = std::ranges::find(assets, path, &Asset::path);
  if (found == assets.end()) return std::nullopt;
  return Response{
      .status = 200,
      .content_type = std::string(content_type(found->path)),
      .body = std::string(found->bytes),
      .headers = {{"Cache-Control", "no-cache"},
                  {"Referrer-Policy", "no-referrer"},
                  {"X-Content-Type-Options", "nosniff"},
                  {"Content-Security-Policy",
                   "default-src 'none'; script-src 'self'; style-src 'self'; "
                   "connect-src 'self'; img-src 'self' data:; base-uri 'none'; "
                   "form-action 'none'; frame-ancestors 'none'"}},
  };
}

}  // namespace maior::api
