#include "server/rule_files.h"

#include <algorithm>
#include <format>
#include <system_error>

#include "rules/settings.h"
#include "rules/toml_read.h"
#include "scan/os.h"
#include "server/state_file.h"
#include "util/utf8.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxFileSize = 1024 * 1024;
constexpr std::size_t kMaxFiles = 200;

std::string shown(const fs::path& path) { return to_utf8_lossy(path.filename().string()); }

rules::LoadError read_error(const fs::path& path, const std::error_code& error) {
  std::string why = error.message();
  if (error == std::errc::operation_not_permitted) {
    why = "not read: it must be your own file that others may not change";
  } else if (error == std::errc::file_too_large) {
    why = "not read: larger than 1 MB";
  } else if (error == std::errc::too_many_symbolic_link_levels) {
    why = "not read: a link";
  }
  return rules::LoadError{.file = shown(path), .message = why};
}

}  // namespace

std::optional<RulePaths> default_rule_paths() {
  const std::optional<std::string> dir = home_folder();
  if (!dir) return std::nullopt;
  const fs::path config = fs::path(*dir) / ".config" / "maior";
  return RulePaths{
      .rules_dir = config / "rules", .settings_file = config / "settings.toml", .home = *dir};
}

UserRuleFiles read_user_rules(const fs::path& dir) {
  UserRuleFiles result;
  std::error_code error;
  std::vector<fs::path> paths;
  for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
    if (it->path().extension() == ".toml") paths.push_back(it->path());
  }
  if (error && error != std::errc::no_such_file_or_directory) {
    result.errors.push_back(rules::LoadError{.file = shown(dir), .message = error.message()});
  }
  std::ranges::sort(paths);
  if (paths.size() > kMaxFiles) {
    result.errors.push_back(rules::LoadError{
        .file = shown(dir), .message = "more than 200 files; the rest are left out"});
    paths.resize(kMaxFiles);
  }
  for (const fs::path& path : paths) {
    auto text = os::read_own_file(path, kMaxFileSize);
    if (!text) {
      result.errors.push_back(read_error(path, text.error()));
      continue;
    }
    result.files.push_back(rules::SourceFile{.name = shown(path), .text = std::move(*text)});
  }
  return result;
}

SettingsFile read_settings_file(const fs::path& file) {
  SettingsFile result;
  auto text = os::read_own_file(file, kMaxFileSize);
  if (!text) {
    if (text.error() != std::errc::no_such_file_or_directory) {
      result.error = read_error(file, text.error());
    }
    return result;
  }
  auto settings = rules::parse_settings(*text, shown(file));
  if (!settings) {
    result.error = std::move(settings.error());
    return result;
  }
  result.settings = std::move(*settings);
  return result;
}

std::expected<rules::Settings, std::string> set_rule_off_in_file(const fs::path& file,
                                                                 std::string_view rule, bool off) {
  const auto writer = lock_state_file(file);
  if (!writer) return std::unexpected(writer.error());
  auto current = read_settings_file(file);
  if (current.error) {
    const auto& error = *current.error;
    return std::unexpected(std::format("{}: {}", error.file, error.message));
  }
  if (rules::set_off(current.settings, rule, off)) {
    const auto text = rules::settings_text(current.settings);
    // Adding an ID or reformatting the list can take a valid file past a reader limit.
    if (auto parsed = rules::parse_settings(text, shown(file)); !parsed)
      return std::unexpected(std::format("{}: {}", parsed.error().file, parsed.error().message));
    if (auto written = write_state_file(file, text); !written)
      return std::unexpected(written.error());
  }
  return std::move(current.settings);
}

}  // namespace maior::server
