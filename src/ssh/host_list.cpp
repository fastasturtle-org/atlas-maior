#include "ssh/host_list.h"

#include <algorithm>
#include <string_view>
#include <unordered_set>

#include "scan/os.h"
#include "ssh/checks.h"
#include "util/utf8.h"

namespace maior::ssh {
namespace {

namespace fs = std::filesystem;

// ssh stops at this depth of Include too.
constexpr int kMaxIncludeDepth = 16;

bool space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

std::vector<std::string_view> words_of(std::string_view text) {
  std::vector<std::string_view> words;
  std::size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && space(text[i])) ++i;
    const std::size_t start = i;
    while (i < text.size() && !space(text[i])) ++i;
    if (i > start) {
      if (text[start] == '#') break;
      std::string_view word = text.substr(start, i - start);
      if (word.size() >= 2 && word.front() == '"' && word.back() == '"') {
        word = word.substr(1, word.size() - 2);
      }
      words.push_back(word);
    }
  }
  return words;
}

bool lower_equal(std::string_view a, std::string_view b) {
  return std::ranges::equal(a, b, [](char x, char y) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return lower(x) == lower(y);
  });
}

bool wildcard_match(std::string_view pattern, std::string_view name) {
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

bool has_wildcard(std::string_view text) { return text.find_first_of("*?") != text.npos; }

class ConfigReader {
 public:
  explicit ConfigReader(const fs::path& home) : home_(home), ssh_dir_(home / ".ssh") {}

  void read(const fs::path& path, int depth) {
    if (depth > kMaxIncludeDepth || left_ == 0 || full()) return;
    const auto text = contents(path);
    if (!text) return;
    left_ -= std::min(left_, text->size());
    std::string_view rest(*text);
    while (!rest.empty() && !full()) {
      const std::size_t end = rest.find('\n');
      line(rest.substr(0, end), depth);
      rest = end == rest.npos ? std::string_view() : rest.substr(end + 1);
    }
  }

  std::vector<std::string> names;

 private:
  std::expected<std::string, std::error_code> contents(const fs::path& path) const {
    if constexpr (os::kFeatures.ssh_stream) {
      auto parent = os::Dir::ssh_folder(home_, path.lexically_relative(ssh_dir_).parent_path());
      if (!parent) return std::unexpected(parent.error());
      return parent->ssh_file(path.filename().string(), left_);
    }
    return os::read_own_file(path, left_);
  }

  [[nodiscard]] bool full() const { return names.size() >= kMaxHostNames; }

  void line(std::string_view text, int depth) {
    std::size_t i = 0;
    while (i < text.size() && space(text[i])) ++i;
    text.remove_prefix(i);
    if (text.empty() || text.front() == '#') return;
    const std::size_t end = text.find_first_of(" \t=");
    const std::string_view keyword = text.substr(0, end);
    std::string_view args = end == text.npos ? std::string_view() : text.substr(end);
    while (!args.empty() && (space(args.front()) || args.front() == '=')) args.remove_prefix(1);
    if (lower_equal(keyword, "host")) {
      for (const std::string_view word : words_of(args)) add_name(word);
    } else if (lower_equal(keyword, "include")) {
      for (const std::string_view word : words_of(args)) include(word, depth);
    }
  }

  void add_name(std::string_view word) {
    if (full() || word.find_first_of("*?!") != word.npos || !valid_host(word)) return;
    if (seen_.emplace(word).second) names.emplace_back(word);
  }

  // Only a file inside ~/.ssh; a wildcard only in the last part of the path.
  void include(std::string_view word, int depth) {
    if (word.empty() || word.find('\0') != word.npos || invalid_utf8_offset(word) != word.size())
      return;
    fs::path path;
    if (word.starts_with("~/")) {
      path = home_ / fs::path(word.substr(2));
    } else if (word.starts_with('/')) {
      path = fs::path(word);
    } else {
      path = ssh_dir_ / fs::path(word);
    }
    path = path.lexically_normal();
    const fs::path inside = path.lexically_relative(ssh_dir_);
    if (inside.empty() || *inside.begin() == ".." || *inside.begin() == ".") return;
    const std::string name = path.filename().string();
    if (has_wildcard(path.parent_path().string())) return;
    if (!has_wildcard(name)) {
      read(path, depth + 1);
      return;
    }
    std::vector<fs::path> found;
    if constexpr (os::kFeatures.ssh_stream) {
      auto parent = os::Dir::ssh_folder(home_, inside.parent_path());
      if (!parent) return;
      const auto read = parent->read_names(4096, [&](std::string_view entry, os::Kind kind) {
        if (kind == os::Kind::file && !entry.starts_with('.') && wildcard_match(name, entry))
          found.push_back(path.parent_path() / fs::path(entry));
        return true;
      });
      if (!read) return;
    } else {
      std::error_code error;
      for (fs::directory_iterator it(path.parent_path(), error), end; !error && it != end;
           it.increment(error)) {
        const std::string entry = it->path().filename().string();
        if (!entry.starts_with('.') && wildcard_match(name, entry)) found.push_back(it->path());
      }
    }
    std::ranges::sort(found);
    for (const fs::path& file : found) read(file, depth + 1);
  }

  fs::path home_;
  fs::path ssh_dir_;
  std::size_t left_ = kMaxConfigBytes;
  std::unordered_set<std::string> seen_;
};

}  // namespace

std::vector<std::string> config_host_names(const fs::path& home) {
  ConfigReader reader(home);
  reader.read(home / ".ssh" / "config", 0);
  return std::move(reader.names);
}

}  // namespace maior::ssh
