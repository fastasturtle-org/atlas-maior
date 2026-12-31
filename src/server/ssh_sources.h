#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "api/sources.h"
#include "removal/confirmation.h"
#include "server/ssh_tunnel.h"

namespace maior::server {

inline constexpr std::size_t kMaxHosts = 4;

struct SshSourceOptions {
  bool enabled = false;
  // The hosts get --allow-delete --confirm-remote, and their questions go to the confirmation.
  bool allow_delete = false;
  std::shared_ptr<removal::Confirmation> confirmation;
  std::optional<std::string> ssh;             // default: default_ssh_program()
  std::optional<std::filesystem::path> home;  // default: home_folder()
  TunnelTimes times;
  std::function<std::uint16_t()> remote_port;  // tests only
  std::function<void(std::string_view)> log;
  HostInstaller install;
  bool bundle_missing = false;
  WorkerLauncher launch_monitor;
};

// Windows: the system OpenSSH client. Otherwise $MAIOR_SSH, else /usr/bin/ssh when it exists, else
// ssh through PATH.
[[nodiscard]] std::string default_ssh_program();

// <home>/.local/state/maior/run/<name>, or /tmp/maior-<uid>/<name> when that path is longer than
// 100 bytes; the folder is made and checked (0700, of this user, not a link).
[[nodiscard]] std::expected<std::filesystem::path, std::string> socket_path(
    const std::filesystem::path& home, std::string_view name);

// The path and query for /api/v1/<route> on the host, built again from the decoded parameters:
// names of a-z and _, at most 32 parameters and 8 KiB; else the reason.
[[nodiscard]] std::expected<std::string, std::string> remote_target(
    std::string_view route, std::span<const std::pair<std::string, std::string>> params);

// The SSH hosts of the local server, each a Tunnel, and the requests passed on to them.
class SshSources final : public api::Sources {
 public:
  explicit SshSources(SshSourceOptions options);
  SshSources(const SshSources&) = delete;
  SshSources& operator=(const SshSources&) = delete;
  ~SshSources() override;

  [[nodiscard]] bool enabled() const override { return options_.enabled; }
  [[nodiscard]] bool bundle_missing() const override { return options_.bundle_missing; }
  [[nodiscard]] std::vector<api::SourceInfo> list() const override;
  [[nodiscard]] std::expected<api::Opened, api::SourceRefusal> open(std::string_view host,
                                                                    std::string_view path) override;
  [[nodiscard]] std::expected<void, api::SourceRefusal> close(std::string_view id) override;
  [[nodiscard]] std::expected<void, api::SourceRefusal> reconnect(std::string_view id) override;
  [[nodiscard]] std::optional<api::RemoteInfo> remote(std::string_view id) const override;
  [[nodiscard]] api::Response pass(std::string_view id, std::string_view route,
                                   const api::Request& request) override;
  [[nodiscard]] std::vector<std::string> host_names() const override;

  // Closes every host; no host opens after it.
  void close_all();

 private:
  [[nodiscard]] std::shared_ptr<Tunnel> find(std::string_view id) const;

  SshSourceOptions options_;
  mutable std::mutex mutex_;
  std::vector<std::pair<std::string, std::shared_ptr<Tunnel>>> tunnels_;  // in the order opened
  bool closed_ = false;
};

}  // namespace maior::server
