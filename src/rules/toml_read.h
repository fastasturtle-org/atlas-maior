#pragma once

#include <expected>
#include <string_view>
#include <vector>

#include "rules/model.h"

namespace maior::rules {

// A whole group file: [group] and [[rule]]. Any unknown key, wrong type or bad value fails the
// file, with the line of the key.
[[nodiscard]] std::expected<Group, LoadError> parse_group(std::string_view text,
                                                          std::string_view file);
// A part of a built-in group: only [[rule]].
[[nodiscard]] std::expected<std::vector<Rule>, LoadError> parse_rules(std::string_view text,
                                                                      std::string_view file);
[[nodiscard]] std::expected<Settings, LoadError> parse_settings(std::string_view text,
                                                                std::string_view file);

}  // namespace maior::rules
