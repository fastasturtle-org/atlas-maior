#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "bench/report.h"

namespace maior::bench {

struct Spec {
  std::string name;
  std::vector<std::string> programs;  // by preference; bare names go through the search path
  std::vector<std::string> args;      // placed before the path
};

struct Tool {
  std::string name;
  std::filesystem::path program;
  std::vector<std::string> before;
  std::vector<std::string> after;
  std::string version;

  [[nodiscard]] std::vector<std::string> argv(const std::filesystem::path& path) const;
  [[nodiscard]] std::string command_line(const std::filesystem::path& path) const;
};

using Found = std::variant<Tool, Skipped>;

// Flags chosen so each tool just totals the tree and stays on one volume, like maior.
[[nodiscard]] std::vector<Spec> reference_specs();

[[nodiscard]] std::optional<std::filesystem::path> find_program(std::string_view name,
                                                                std::string_view search_path);

[[nodiscard]] bool is_gnu_coreutils(std::string_view version_text);

// stdout + stderr: BSD du has no --version and only complains on stderr.
[[nodiscard]] std::string version_text(const std::filesystem::path& program);

[[nodiscard]] std::string version_line(std::string_view name, std::string_view text,
                                       std::string_view macos);

[[nodiscard]] std::vector<Found> detect(const std::vector<Spec>& specs,
                                        std::string_view search_path, std::string_view macos);

[[nodiscard]] std::expected<Sample, std::string> run_once(const Tool& tool,
                                                          const std::filesystem::path& path);

}  // namespace maior::bench
