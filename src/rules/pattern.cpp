#include "rules/pattern.h"

#include <algorithm>

#include "scan/windows_rule_paths.h"
#include "util/path_root.h"

namespace maior::rules {

bool glob_match(std::string_view pattern, std::string_view name) {
  std::size_t p = 0;
  std::size_t n = 0;
  std::size_t star = std::string_view::npos;
  std::size_t resume = 0;
  while (n < name.size()) {
    if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n])) {
      ++p;
      ++n;
    } else if (p < pattern.size() && pattern[p] == '*') {
      star = p++;
      resume = n;
    } else if (star != std::string_view::npos) {
      p = star + 1;
      n = ++resume;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*') ++p;
  return p == pattern.size();
}

bool has_wildcard(std::string_view pattern) {
  return pattern.find_first_of("*?") != std::string_view::npos;
}

std::vector<std::string_view> path_parts(std::string_view path) {
  std::vector<std::string_view> parts;
  std::size_t start = 0;
  while (start < path.size()) {
    const std::size_t end = std::min(path.find('/', start), path.size());
    if (end > start) parts.push_back(path.substr(start, end - start));
    start = end + 1;
  }
  return parts;
}

namespace {

std::expected<std::string, std::string> expanded(std::string_view text, std::string_view home) {
  if (text == "~") return std::string(home);
  if (text.starts_with("~/")) {
    if (home.empty()) return std::unexpected("'~' needs a home folder");
    return std::string(home) + std::string(text.substr(1));
  }
  return std::string(text);
}

std::expected<std::vector<PathPart>, std::string> split(std::string_view path) {
  if (!starts_at_root(path)) return std::unexpected("a path must start with '/' or '~/'");
  std::vector<PathPart> parts;
  // A drive (Windows) is the first part, as in path_parts.
  std::size_t start = path.starts_with('/') ? 1 : 0;
  while (start <= path.size()) {
    const std::size_t end = std::min(path.find('/', start), path.size());
    const std::string_view part = path.substr(start, end - start);
    start = end + 1;
    if (part.empty()) {
      if (end == path.size()) break;
      return std::unexpected("a path must not have an empty part");
    }
    if (part == "." || part == "..") return std::unexpected("a path must not have '.' or '..'");
    PathPart item{.text = std::string(part)};
    if (part == "**") {
      if (parts.empty()) return std::unexpected("'**' must not be the first part of a path");
      item.type = PathPart::Type::any_folders;
    } else if (part.find("**") != std::string_view::npos) {
      return std::unexpected("'**' must be a whole part of a path");
    } else if (has_wildcard(part)) {
      item.type = PathPart::Type::glob;
    }
    parts.push_back(std::move(item));
  }
  return parts;
}

bool part_matches(const PathPart& part, std::string_view name) {
  switch (part.type) {
    case PathPart::Type::literal:
      return part.text == name;
    case PathPart::Type::glob:
      return glob_match(part.text, name);
    case PathPart::Type::any_folders:
      return true;
  }
  return false;
}

}  // namespace

std::expected<PathPattern, std::string> compile_path(std::string_view text, std::string_view home) {
  const auto path = expanded(text, home);
  if (!path) return std::unexpected(path.error());
  auto parts = split(*path);
  if (!parts) return std::unexpected(parts.error());
  PathPattern pattern{.parts = std::move(*parts)};
  pattern.literal = std::ranges::all_of(
      pattern.parts, [](const PathPart& p) { return p.type == PathPart::Type::literal; });
  return pattern;
}

std::expected<void, std::string> check_path(std::string_view text) {
  const auto pattern = compile_path(text, "/home");
  if (!pattern) return std::unexpected(pattern.error());
  return {};
}

bool PathPattern::matches(std::string_view path) const {
  const std::string key = windows_case ? os::windows_case_key(path) : std::string{};
  const std::vector<std::string_view> names =
      path_parts(windows_case ? std::string_view(key) : path);
  // can[i][j]: the first i parts match the first j names.
  std::vector<std::vector<char>> can(parts.size() + 1, std::vector<char>(names.size() + 1, 0));
  can[0][0] = 1;
  for (std::size_t i = 1; i <= parts.size(); ++i) {
    const PathPart& part = parts[i - 1];
    for (std::size_t j = 0; j <= names.size(); ++j) {
      if (part.type == PathPart::Type::any_folders) {
        can[i][j] = can[i - 1][j] || (j > 0 && can[i][j - 1]);
      } else {
        can[i][j] = j > 0 && can[i - 1][j - 1] && part_matches(part, names[j - 1]);
      }
    }
  }
  return can[parts.size()][names.size()] != 0;
}

}  // namespace maior::rules
