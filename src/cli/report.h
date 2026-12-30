#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "cli/summary.h"
#include "scan/timing.h"

namespace maior::cli {

[[nodiscard]] std::string human_size(std::uint64_t bytes);

[[nodiscard]] std::string format_text(const Summary& summary);

[[nodiscard]] std::string format_json(const Summary& summary);

[[nodiscard]] std::string format_diagnostics(const ScanOptions& options, const ScanResult& result,
                                             Span elapsed, std::optional<std::uint64_t> peak);

}  // namespace maior::cli
