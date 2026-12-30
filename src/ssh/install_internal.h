#pragma once

#include <chrono>
#include <expected>
#include <span>
#include <stop_token>
#include <string>

#include "ssh/bundle.h"

namespace maior::ssh::detail {

// The tests exercise the transfer with small, inert images and a local stand-in for ssh.
[[nodiscard]] std::expected<void, std::string> install_images(const std::string& ssh,
                                                              const std::string& host,
                                                              std::stop_token stop,
                                                              std::span<const LinuxImage> images,
                                                              std::chrono::milliseconds timeout);

}  // namespace maior::ssh::detail
