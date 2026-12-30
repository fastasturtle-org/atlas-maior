#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "api/message.h"

namespace maior::api {

// One file of the web UI, built into the binary. path has no leading slash: "index.html".
struct Asset {
  std::string_view path;
  std::string_view bytes;
};

// A short stable id of the page files: 16 hex digits of FNV-1a over each path and its bytes, in
// the order of the span. The same files give the same id in every process.
[[nodiscard]] std::string build_id(std::span<const Asset> assets);

[[nodiscard]] std::string_view content_type(std::string_view path);

// "/" is index.html. nullopt for a path that is not an asset.
[[nodiscard]] std::optional<Response> static_file(std::span<const Asset> assets,
                                                  std::string_view url_path);

}  // namespace maior::api
