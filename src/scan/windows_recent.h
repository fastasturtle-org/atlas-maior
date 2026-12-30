#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace maior::os::win {

[[nodiscard]] std::vector<std::wstring> recent_folders(const std::filesystem::path& data);
void remember_folder(const std::filesystem::path& data, std::wstring_view path);
bool clear_recent_folders(const std::filesystem::path& data);

}  // namespace maior::os::win
