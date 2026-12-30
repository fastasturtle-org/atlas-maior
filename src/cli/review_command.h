#pragma once

#include <optional>
#include <span>
#include <string>

#include "cli/session.h"

namespace maior::cli {

[[nodiscard]] SessionResult<std::string> review_command(const std::optional<Session>& selected,
                                                        std::span<const std::string> paths,
                                                        bool json);

}  // namespace maior::cli
