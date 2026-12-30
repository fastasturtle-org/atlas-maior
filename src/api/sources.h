#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "api/message.h"

namespace maior::api {

// The state of a host tree, as GET trees/<id>/status shows it in `remote`.
struct RemoteInfo {
  std::string host;
  std::string path;
  std::string state;  // connecting, installing, checking, ready, failed
  std::optional<std::string> problem;
  std::optional<std::string> message;
  std::string local_version;
  std::optional<std::string> command;
};

struct SourceInfo {
  std::string id;
  RemoteInfo remote;
};

struct Opened {
  std::string id;
  bool created = false;
};

// failed: this server cannot make the forward (no home folder, no private run folder).
enum class SourceError {
  bad_host,
  bad_parameter,
  not_supported,
  too_many,
  no_tree,
  connected,
  failed
};

struct SourceRefusal {
  SourceError error = SourceError::no_tree;
  std::string message;
};

// The SSH hosts of a server, next to its own tree (the Backend). The server layer implements it.
class Sources {
 public:
  virtual ~Sources() = default;

  // A server that is itself a host endpoint opens no host.
  [[nodiscard]] virtual bool enabled() const = 0;
  [[nodiscard]] virtual bool bundle_missing() const { return false; }
  [[nodiscard]] virtual std::vector<SourceInfo> list() const = 0;
  // The path is checked here; an empty path is the home folder.
  [[nodiscard]] virtual std::expected<Opened, SourceRefusal> open(std::string_view host,
                                                                  std::string_view path) = 0;
  [[nodiscard]] virtual std::expected<void, SourceRefusal> close(std::string_view id) = 0;
  [[nodiscard]] virtual std::expected<void, SourceRefusal> reconnect(std::string_view id) = 0;
  // nullopt: no open source has the id.
  [[nodiscard]] virtual std::optional<RemoteInfo> remote(std::string_view id) const = 0;
  // A request for /api/v1/<route> of the host, passed on with the method and the parameters of
  // `request`. A failure of the tunnel gives a 502 answer.
  [[nodiscard]] virtual Response pass(std::string_view id, std::string_view route,
                                      const Request& request) = 0;
  [[nodiscard]] virtual std::vector<std::string> host_names() const = 0;
};

}  // namespace maior::api
