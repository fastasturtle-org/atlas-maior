#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace maior::store {

// Compare protected folder names without case on macOS and Windows.
[[nodiscard]] std::string path_key(std::string_view path);

// The keys (path_key) of the folders that macOS guards by privacy permissions: a process without
// the grant cannot list them. Each home gives its own; give every spelling of the home (as set,
// canonical, of the account). The shape holds no path hash for anything inside them.
[[nodiscard]] std::vector<std::string> protected_folders(std::span<const std::string> homes);

}  // namespace maior::store
