#include "scan/windows_recent.h"

#include <algorithm>
#include <span>

#include "scan/os.h"
#include "scan/windows_util.h"
#include "util/path_root.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
using Paths = std::vector<std::wstring>;
constexpr auto kFile = L"recent-folders.txt";
constexpr auto kLock = L"recent-folders.lock";
constexpr std::size_t kLimit = 10;
constexpr std::size_t kMaxPath = 32767;
constexpr std::size_t kMaxBytes = kLimit * (3 * kMaxPath + 1);

bool same(std::wstring_view a, std::wstring_view b) {
  return ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool device_name(std::wstring_view name) {
  auto stem = name.substr(0, name.find(L'.'));
  while (stem.ends_with(L' ')) stem.remove_suffix(1);
  for (const auto* device : {L"CON", L"NUL", L"AUX", L"PRN", L"CONIN$", L"CONOUT$"}) {
    if (same(stem, device)) return true;
  }
  constexpr std::wstring_view digits = L"123456789¹²³";
  return stem.size() == 4 && digits.contains(stem.back()) &&
         (same(stem.substr(0, 3), L"COM") || same(stem.substr(0, 3), L"LPT"));
}

// Validate the spelling without probing removable or unavailable volumes.
bool valid(std::wstring_view path) {
  if (path.size() > kMaxPath || !full_path(tree_path(path)) || path[2] != L'\\') return false;
  path.remove_prefix(3);
  if (path.empty()) return true;
  if (path.ends_with(L'\\') || path.find_first_of(L"/:<>\"|?*") != path.npos ||
      std::ranges::any_of(path, [](wchar_t c) { return c < L' '; }))
    return false;
  while (true) {
    const auto slash = path.find(L'\\');
    const auto name = path.substr(0, slash);
    if (name.empty() || name.size() > 255 || name.ends_with(L' ') || name.ends_with(L'.') ||
        device_name(name))
      return false;
    if (slash == path.npos) return true;
    path.remove_prefix(slash + 1);
  }
}

bool local_directory(const fs::path& data) {
  if (!full_path(tree_path(data.native()))) return false;
  const DWORD flags = ::GetFileAttributesW(data.c_str());
  return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY) &&
         !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
}

// A transient read failure must not replace the previous list with a single item.
bool append_history(const fs::path& file, Paths& paths) {
  const auto input = open_private_input(file);
  if (!input) {
    return ::GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES &&
           ::GetLastError() == ERROR_FILE_NOT_FOUND;
  }
  if (input->size > kMaxBytes) return true;
  std::string text(static_cast<std::size_t>(input->size), '\0');
  if (!read_exact(input->fd, std::as_writable_bytes(std::span(text)))) return false;
  std::string_view rest = text;
  while (paths.size() < kLimit) {
    const auto end = rest.find('\n');
    if (end == rest.npos) break;
    const auto line = rest.substr(0, end);
    rest.remove_prefix(end + 1);
    auto path = to_wide(line);
    if (!valid(path) || to_utf8(path) != line) continue;
    if (std::ranges::none_of(paths, [&](const auto& seen) { return same(path, seen); })) {
      paths.push_back(std::move(path));
    }
  }
  return true;
}

}  // namespace

std::vector<std::wstring> recent_folders(const fs::path& data) {
  Paths paths;
  if (local_directory(data)) append_history(data / kFile, paths);
  return paths;
}

void remember_folder(const fs::path& data, std::wstring_view path) {
  if (!full_path(tree_path(data.native())) || path.size() > kMaxPath) return;
  std::wstring normalized(path);
  std::ranges::replace(normalized, L'/', L'\\');
  if (!valid(normalized) || to_wide(to_utf8(normalized)) != normalized) return;
  std::error_code error;
  fs::create_directory(data, error);
  if (error || !local_directory(data)) return;
  const auto lock = lock_private_file(data / kLock);
  Paths paths{normalized};
  if (!lock || !append_history(data / kFile, paths)) return;
  std::string text;
  for (const auto& entry : paths) text += to_utf8(entry) + '\n';
  const std::string_view content = text;
  (void)replace_private_file(data / kFile, {&content, 1});
}

bool clear_recent_folders(const fs::path& data) {
  if (!local_directory(data)) return false;
  const auto lock = lock_private_file(data / kLock);
  return lock && forget_private_file(data / kFile);
}

}  // namespace maior::os::win
