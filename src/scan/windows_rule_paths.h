#pragma once

#include <string>
#include <string_view>

namespace maior::os {

struct WindowsRulePaths {
  std::string profile;
  std::string local;
  std::string roaming;
  std::string temp;
  std::string windows;
  std::string system;
  std::string system_x86;
  std::string program_files;
  std::string program_files_x86;
  std::string program_data;
  std::string user_programs;
};

#if defined(_WIN32)
[[nodiscard]] WindowsRulePaths windows_rule_paths();
[[nodiscard]] std::string windows_case_key(std::string_view text);
#else
inline WindowsRulePaths windows_rule_paths() { return {}; }
inline std::string windows_case_key(std::string_view text) { return std::string(text); }
#endif

}  // namespace maior::os
