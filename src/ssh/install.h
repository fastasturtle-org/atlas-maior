#pragma once

#include <expected>
#include <stop_token>
#include <string>

namespace maior::ssh {

// One transfer to an explicitly selected, known host. Only before the remote server starts.
[[nodiscard]] std::expected<void, std::string> install_linux(const std::string& ssh,
                                                             const std::string& host,
                                                             std::stop_token stop);

}  // namespace maior::ssh
