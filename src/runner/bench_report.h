#pragma once

#include <expected>
#include <filesystem>
#include <string>

#include "runner/protocol.h"

namespace maior::runner {

struct SavedReport {
  std::string text;
  std::filesystem::path file;
};

[[nodiscard]] std::expected<SavedReport, std::string> save_runner_report(
    const Response& response, const std::filesystem::path& out_dir);

}  // namespace maior::runner
