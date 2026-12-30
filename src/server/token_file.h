#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace maior::server {

// The token in the file, or a new one written to a new file with mode 0600. The file must not be
// open to other users, and the token must pass api::token_problem.
[[nodiscard]] std::expected<std::string, std::string> load_or_create_token(
    const std::filesystem::path& path);

}  // namespace maior::server
