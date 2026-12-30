#pragma once

#include <span>
#include <string_view>

namespace maior::cli {

int run_session_command(std::span<const std::string_view> args);

}  // namespace maior::cli
