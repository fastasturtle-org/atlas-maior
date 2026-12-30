#include "scan/windows_rule_paths.h"

#include "util/path_root.h"

// clang-format off
#include "scan/windows_util.h"
#include <shlobj.h>
// clang-format on

namespace maior::os {
namespace {

std::string known_folder(const KNOWNFOLDERID& id) {
  PWSTR found = nullptr;
  std::string path;
  if (SUCCEEDED(::SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &found)) && found) {
    path = win::tree_path(found);
  }
  ::CoTaskMemFree(found);
  return path;
}

std::string temporary_folder() {
  // GetTempPath may expand a relative value or fall back to the profile or Windows.
  std::string configured;
  for (auto name : {L"TMP", L"TEMP"}) {
    const DWORD capacity = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (!capacity) continue;
    std::wstring value(capacity, L'\0');
    const DWORD length = ::GetEnvironmentVariableW(name, value.data(), capacity);
    if (!length || length >= capacity) return {};
    value.resize(length);
    configured = win::tree_path(value);
    break;
  }
  if (!full_path(configured)) return {};
  const DWORD size = ::GetTempPathW(0, nullptr);
  if (size == 0) return {};
  std::wstring path(size, L'\0');
  const DWORD count = ::GetTempPathW(size, path.data());
  if (count == 0 || count >= size) return {};
  path.resize(count);
  auto reported = win::tree_path(path);
  if (configured.ends_with('/')) configured.pop_back();
  if (reported.ends_with('/')) reported.pop_back();
  if (windows_case_key(configured) != windows_case_key(reported)) return {};
  return reported;
}

}  // namespace

WindowsRulePaths windows_rule_paths() {
  return {.profile = known_folder(FOLDERID_Profile),
          .local = known_folder(FOLDERID_LocalAppData),
          .roaming = known_folder(FOLDERID_RoamingAppData),
          .temp = temporary_folder(),
          .windows = known_folder(FOLDERID_Windows),
          .system = known_folder(FOLDERID_System),
          .system_x86 = known_folder(FOLDERID_SystemX86),
          .program_files = known_folder(FOLDERID_ProgramFiles),
          .program_files_x86 = known_folder(FOLDERID_ProgramFilesX86),
          .program_data = known_folder(FOLDERID_ProgramData),
          .user_programs = known_folder(FOLDERID_UserProgramFiles)};
}

std::string windows_case_key(std::string_view text) {
  if (text.empty()) return {};
  const std::wstring wide = win::to_wide(text);
  const int count = static_cast<int>(wide.size());
  const int size = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, wide.data(), count,
                                   nullptr, 0, nullptr, nullptr, 0);
  if (size <= 0) return std::string(text);
  std::wstring key(static_cast<std::size_t>(size), L'\0');
  if (!::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, wide.data(), count, key.data(), size,
                       nullptr, nullptr, 0)) {
    return std::string(text);
  }
  return win::to_utf8(key);
}

}  // namespace maior::os
