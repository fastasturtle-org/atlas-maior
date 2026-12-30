#pragma once

#include <optional>

#include "cli/summary.h"
#include "util/json.h"
#include "util/json_value.h"

namespace maior::cli {

void write_summary(JsonWriter& json, const Summary& summary);

// Inverse of write_summary; nullopt on any missing or mistyped field.
[[nodiscard]] std::optional<Summary> read_summary(const JsonValue& value);

}  // namespace maior::cli
