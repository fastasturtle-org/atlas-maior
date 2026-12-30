#pragma once

#include "scan/os.h"

namespace maior::os::win {

[[nodiscard]] std::expected<Child, std::error_code> start_window_helper(
    std::span<const std::string> argv, wchar_t* environment, Fd& process);

}  // namespace maior::os::win
