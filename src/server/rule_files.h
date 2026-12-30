#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "rules/catalog.h"
#include "rules/model.h"

namespace maior::server {

struct RulePaths {
  std::filesystem::path rules_dir;      // *.toml, one group each
  std::filesystem::path settings_file;  // written by the server
  std::string home;
};

// <home>/.config/maior/rules and <home>/.config/maior/settings.toml, with home_folder()
// (state_file.h); nullopt without a home.
[[nodiscard]] std::optional<RulePaths> default_rule_paths();

struct UserRuleFiles {
  std::vector<rules::SourceFile> files;
  std::vector<rules::LoadError> errors;  // files that could not be read
};

// A missing folder has no files and no error. A link, a file of another user or one that others
// may change is refused, as the server would then run rules that someone else wrote.
[[nodiscard]] UserRuleFiles read_user_rules(const std::filesystem::path& dir);

struct SettingsFile {
  rules::Settings settings;
  std::optional<rules::LoadError> error;  // the settings are empty then
};

[[nodiscard]] SettingsFile read_settings_file(const std::filesystem::path& file);
[[nodiscard]] std::expected<void, std::string> write_settings_file(
    const std::filesystem::path& file, const rules::Settings& settings);

}  // namespace maior::server
