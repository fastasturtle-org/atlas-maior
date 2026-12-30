#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "api/sources.h"

namespace maior::api {

// GET /api/v1/sources: the local tree first, then each host.
[[nodiscard]] std::string sources_body(std::string_view local_root,
                                       std::span<const SourceInfo> hosts);
// POST /api/v1/sources/open.
[[nodiscard]] std::string opened_body(const Opened& opened);
// GET /api/v1/ssh/hosts.
[[nodiscard]] std::string hosts_body(std::span<const std::string> names);
// GET trees/<id>/status of a host that is not ready: the local build and `remote`.
[[nodiscard]] std::string remote_status_body(const RemoteInfo& remote, std::string_view build);
// GET trees/<id>/status of a ready host: its status with `remote` added and `build` of this
// server; nullopt when the answer of the host is no JSON object.
[[nodiscard]] std::optional<std::string> host_status_body(std::string_view remote_body,
                                                          const RemoteInfo& remote,
                                                          std::string_view build);

}  // namespace maior::api
