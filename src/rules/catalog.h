#pragma once

#include <span>
#include <string>
#include <vector>

#include "rules/model.h"

namespace maior::rules {

struct SourceFile {
  std::string name;  // for errors and the listing
  std::string text;
};

// All groups in the order of precedence ties: built-in ones in their order, then the user's by
// file name. A user group with the id of a built-in one takes its place.
struct Catalog {
  std::vector<Group> groups;
  std::vector<LoadError> errors;
};

// Built-in files: "<group>.toml" holds a group; "<group>.<part>.toml" only rules of that group.
// A built-in error is a bug, but it is reported the same way.
[[nodiscard]] Catalog load_catalog(std::span<const SourceFile> builtin,
                                   std::span<const SourceFile> user);

}  // namespace maior::rules
