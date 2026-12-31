#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "util/fd.h"

namespace maior::server {

// The one home folder of the server: of the rule files, the settings, the state files, the `~` of
// rules and of the dialog, and of the protection. $HOME when it is an absolute path without an
// empty, "." or ".." part (so a test can move it), else the home of the user database. The
// protection keeps the home of the user database too (protected_identities).
[[nodiscard]] std::optional<std::string> home_folder();
// An explicit HOME must agree with the home used by the settings. Windows can use its profile
// when HOME is absent. An invalid override disables the preview on every system.
[[nodiscard]] bool preview_home_matches(std::string_view resolved);

// <home>/.local/state/maior/<name>; nullopt without a home folder.
[[nodiscard]] std::optional<std::filesystem::path> state_file(std::string_view name);

// Each missing directory gets mode 0700. The last one must be a directory, not a link.
[[nodiscard]] std::expected<void, std::string> make_private_dirs(const std::filesystem::path& dir);

// Hold the sibling lock from before reading the current contents until after replacement.
// Allow a short wait for another writer. Optional statistics use a smaller budget than edits.
[[nodiscard]] std::expected<Fd, std::string> lock_state_file(
    const std::filesystem::path& file, std::chrono::milliseconds wait = std::chrono::seconds(1));

// The directory with make_private_dirs, then the text in a new 0600 file renamed over the path.
[[nodiscard]] std::expected<void, std::string> write_state_file(const std::filesystem::path& file,
                                                                std::string_view text);

}  // namespace maior::server
