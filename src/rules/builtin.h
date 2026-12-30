#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "rules/catalog.h"

namespace maior::rules {

struct BuiltinFile {
  std::string_view name;
  std::string_view text;
};

// The files of src/rules/builtin, in the order of precedence ties.
[[nodiscard]] std::span<const BuiltinFile> builtin_files();

[[nodiscard]] inline std::vector<SourceFile> builtin_sources() {
  std::vector<SourceFile> sources;
  for (const BuiltinFile& file : builtin_files()) {
    sources.push_back(SourceFile{.name = std::string(file.name), .text = std::string(file.text)});
  }
  return sources;
}

}  // namespace maior::rules
