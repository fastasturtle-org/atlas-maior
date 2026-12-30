#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

#include "runner/protocol.h"

namespace maior::runner {

struct Context {
  std::filesystem::path state_dir;
  std::filesystem::path home;  // the probe looks below it
  std::filesystem::path maior_bin;
  std::string commit;
};

// Handles one request end to end. When the lock is busy or the state dir is unwritable it
// returns an error and leaves no result behind.
[[nodiscard]] std::expected<Response, std::string> serve(const Context& context);

// Temp file + rename: the polling client never sees a half-written file.
[[nodiscard]] std::expected<void, std::string> write_atomic(const std::filesystem::path& dir,
                                                            std::string_view name,
                                                            std::string_view text);

}  // namespace maior::runner
