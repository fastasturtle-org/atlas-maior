#pragma once

#include <string>
#include <string_view>

#include "rules/model.h"

namespace maior::rules {

// The settings file in a fixed form: comments of the owner do not survive a change from the page.
[[nodiscard]] std::string settings_text(const Settings& settings);

// True if the settings changed.
bool set_off(Settings& settings, std::string_view rule, bool off);

}  // namespace maior::rules
