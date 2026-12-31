#pragma once

#include <span>

#include "api/access.h"
#include "api/backend.h"
#include "api/message.h"
#include "api/sources.h"
#include "api/static_files.h"
#include "util/function_ref.h"

namespace maior::api {

inline constexpr std::uint64_t kMaxLimit = 1000;
inline constexpr std::size_t kMaxRemoveEntries = 1000;
inline constexpr std::uint64_t kMaxRects = 100000;
inline constexpr double kMaxPixels = 16384;
inline constexpr std::uint64_t kMaxSearchLimit = 200;
inline constexpr std::size_t kMaxQueryBytes = 256;

// The HTTP API, version 1, without HTTP: a request in, a response out. Safe to call from many
// threads when the backend is.
class Api {
 public:
  // The public instance ID is separate from authentication and survives rescans.
  Api(Backend& backend, AccessRules rules, std::span<const Asset> assets,
      Sources* sources = nullptr, std::string instance = make_token().substr(0, 32))
      : backend_(backend),
        rules_(std::move(rules)),
        assets_(assets),
        build_(build_id(assets)),
        sources_(sources),
        instance_(std::move(instance)) {}

  [[nodiscard]] Response handle(const Request& request) const;

  using Handler = Response (Api::*)(const Request&) const;
  struct Route {
    std::string_view path;
    std::string_view method;
    Handler handler;
  };
  // Every route of the API. A path that is not here gets 404 and reaches no handler.
  [[nodiscard]] static std::span<const Route> routes();

 private:
  [[nodiscard]] Response handle_api(const Request& request) const;
  [[nodiscard]] Response dispatch(const Request& request) const;
  [[nodiscard]] Response handle_static(const Request& request) const;
  [[nodiscard]] Response handle_tree(const Request& request) const;
  [[nodiscard]] Response tree_route(const Request& request, std::string_view id,
                                    std::string_view route) const;
  [[nodiscard]] Response with_tree(const Request& request,
                                   FunctionRef<Response(const ReadyScan&)> handler) const;

  [[nodiscard]] Response status(const Request& request) const;
  [[nodiscard]] Response groups(const Request& request) const;
  [[nodiscard]] Response rescan(const Request& request) const;
  [[nodiscard]] Response scan_mount(const Request& request) const;
  [[nodiscard]] Response forget_cache(const Request& request) const;
  [[nodiscard]] Response shape(const Request& request) const;
  [[nodiscard]] Response cancel_scan(const Request& request) const;
  [[nodiscard]] Response scan_map(const Request& request) const;
  [[nodiscard]] Response scan_folder(const Request& request) const;
  [[nodiscard]] Response node(const Request& request) const;
  [[nodiscard]] Response children(const Request& request) const;
  [[nodiscard]] Response treemap(const Request& request) const;
  [[nodiscard]] Response resolve(const Request& request) const;
  [[nodiscard]] Response breakdown(const Request& request) const;
  [[nodiscard]] Response search(const Request& request) const;
  [[nodiscard]] Response reveal(const Request& request) const;
  [[nodiscard]] Response start_delete(const Request& request) const;
  [[nodiscard]] Response delete_progress(const Request& request) const;
  [[nodiscard]] Response set_view(const Request& request) const;
  [[nodiscard]] Response set_add(const Request& request) const;
  [[nodiscard]] Response mark_drive_folder(const Request& request) const;
  [[nodiscard]] Response set_keep(const Request& request) const;
  [[nodiscard]] Response set_remove(const Request& request) const;
  [[nodiscard]] Response set_unkeep(const Request& request) const;
  [[nodiscard]] Response set_clear(const Request& request) const;
  [[nodiscard]] Response set_undo(const Request& request) const;
  [[nodiscard]] Response set_delete(const Request& request) const;
  [[nodiscard]] Response set_delete_progress(const Request& request) const;
  [[nodiscard]] Response rules_list(const Request& request) const;
  [[nodiscard]] Response rules_places(const Request& request) const;
  [[nodiscard]] Response rules_reload(const Request& request) const;
  [[nodiscard]] Response rules_rule(const Request& request) const;
  [[nodiscard]] Response sources(const Request& request) const;
  [[nodiscard]] Response sources_open(const Request& request) const;
  [[nodiscard]] Response sources_close(const Request& request) const;
  [[nodiscard]] Response ssh_hosts(const Request& request) const;

  Backend& backend_;
  AccessRules rules_;
  std::span<const Asset> assets_;
  std::string build_;  // of the page files, once
  Sources* sources_;
  const std::string instance_;
};

}  // namespace maior::api
