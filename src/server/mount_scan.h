#pragma once

#include "server/service.h"

namespace maior::server {

// Paths are taken only from the ready tree. Validate the mount again in the worker.
[[nodiscard]] bool system_mount(std::string_view path, std::string_view system);
[[nodiscard]] std::expected<ScanOutcome, std::string> scan_mount(const ScanFunction& scan,
                                                                 const api::ReadyScan& previous,
                                                                 tree::NodeRef node,
                                                                 ScanProgress& progress,
                                                                 std::stop_token stop);

}  // namespace maior::server
