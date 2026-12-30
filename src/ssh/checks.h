#pragma once

#include <string>
#include <string_view>

namespace maior::ssh {

// 1 to 255 bytes of A-Z a-z 0-9 . _ : @ -, at most one @, not starting with '-': nothing that ssh
// could take as an option, and nothing a shell would expand.
[[nodiscard]] bool valid_host(std::string_view host);

// At most 4096 bytes, no NUL and no control character; "~", "~/..." or "/...".
[[nodiscard]] bool valid_remote_path(std::string_view path);

// "h-" and 10 hex digits of FNV-1a 64 over the host, a zero byte and the path.
[[nodiscard]] std::string tree_id(std::string_view host, std::string_view path);

// The form of tree_id.
[[nodiscard]] bool valid_tree_id(std::string_view id);

}  // namespace maior::ssh
