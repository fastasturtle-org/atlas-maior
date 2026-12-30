#pragma once

#include <span>

#include "api/static_files.h"

namespace maior::server {

// The built web UI, embedded in the binary. Has index.html even when the UI is not built.
[[nodiscard]] std::span<const api::Asset> web_assets();

}  // namespace maior::server
