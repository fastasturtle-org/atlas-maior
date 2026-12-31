#pragma once

#include <string>
#include <string_view>

#include "api/backend.h"

namespace maior::api {

// GET /api/v1/status. `build` names the page files; ssh_sources: the server can open hosts.
[[nodiscard]] std::string status_body(const Status& status, std::string_view build,
                                      bool ssh_sources, bool ssh_bundle_missing,
                                      std::string_view instance);
// GET /api/v1/shape.
[[nodiscard]] std::string shape_body(const ShapeMap& map, double width, double height);
// GET /api/v1/scan/map.
[[nodiscard]] std::string scan_map_body(const ScanMap& map);
// GET /api/v1/scan/folder.
[[nodiscard]] std::string scan_folder_body(const FolderMap& map);

}  // namespace maior::api
