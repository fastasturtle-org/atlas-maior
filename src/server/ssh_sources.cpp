#include "server/ssh_sources.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <system_error>

#include "api/json_body.h"
#include "http/unix_client.h"
#include "scan/os.h"
#include "server/state_file.h"
#include "ssh/checks.h"
#include "ssh/host_list.h"
#include "ssh/remote_command.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxParams = 32;
constexpr std::size_t kMaxQueryBytes = 8 * 1024;
// sun_path has 104 bytes on macOS, 108 on Linux.
constexpr std::size_t kMaxSocketPath = 100;

bool name_char(char c) { return (c >= 'a' && c <= 'z') || c == '_'; }

bool unreserved(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '.' || c == '_' || c == '~';
}

std::string encoded(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (unreserved(c)) {
      out += c;
    } else {
      out += std::format("%{:02X}", static_cast<unsigned char>(c));
    }
  }
  return out;
}

bool digits(std::string_view text) {
  return !text.empty() && text.size() <= 10 &&
         std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

api::RemoteInfo remote_info(const Tunnel& tunnel) {
  const TunnelStatus status = tunnel.status();
  api::RemoteInfo info{.host = tunnel.options().host,
                       .path = tunnel.options().path,
                       .state = std::string(tunnel_state_name(status.state)),
                       .local_version = std::string(ssh::version_text()),
                       .command = status.command};
  if (const auto problem = tunnel_problem_name(status.problem))
    info.problem = std::string(*problem);
  if (!status.message.empty()) info.message = status.message;
  return info;
}

api::SourceRefusal refusal(api::SourceError error, std::string message) {
  return api::SourceRefusal{.error = error, .message = std::move(message)};
}

}  // namespace

std::string default_ssh_program() {
  if constexpr (os::kFeatures.ssh_stream) return os::windows_ssh_program();
  const char* program = std::getenv("MAIOR_SSH");
  if (program != nullptr && *program != '\0') return program;
  std::error_code error;
  if (fs::exists("/usr/bin/ssh", error)) return "/usr/bin/ssh";
  return "ssh";
}

std::expected<fs::path, std::string> socket_path(const fs::path& home, std::string_view name) {
  fs::path dir = home / ".local" / "state" / "maior" / "run";
  if ((dir / name).string().size() > kMaxSocketPath) {
    dir = fs::path("/tmp") / std::format("maior-{}", os::user_id());
  } else if (auto made = make_private_dirs(dir.parent_path()); !made) {
    return std::unexpected(made.error());
  }
  if (const auto own = os::own_private_dir(dir); !own) {
    return std::unexpected(
        std::format("cannot use {} for the forward: {}", dir.string(), own.error().message()));
  }
  return dir / name;
}

std::expected<std::string, std::string> remote_target(
    std::string_view route, std::span<const std::pair<std::string, std::string>> params) {
  if (route == "set/mark-drive-folder") return std::unexpected("drive review is local only");
  if (params.size() > kMaxParams) {
    return std::unexpected(std::format("at most {} parameters", kMaxParams));
  }
  std::string query;
  std::size_t bytes = 0;
  for (const auto& [name, value] : params) {
    if (name.empty() || !std::ranges::all_of(name, name_char)) {
      return std::unexpected("a parameter name may have only a-z and _");
    }
    bytes += name.size() + value.size();
    if (bytes > kMaxQueryBytes) return std::unexpected("the parameters are longer than 8 KiB");
    query += query.empty() ? '?' : '&';
    query += name;
    query += '=';
    query += encoded(value);
  }
  return std::format("/api/v1/{}{}", route, query);
}

SshSources::SshSources(SshSourceOptions options) : options_(std::move(options)) {
  // An answer to a host whose ssh has ended must not end this process.
  if (options_.enabled) os::ignore_broken_pipe();
}

SshSources::~SshSources() { close_all(); }

std::shared_ptr<Tunnel> SshSources::find(std::string_view id) const {
  const std::lock_guard lock(mutex_);
  for (const auto& [key, tunnel] : tunnels_) {
    if (key == id) return tunnel;
  }
  return nullptr;
}

std::vector<api::SourceInfo> SshSources::list() const {
  std::vector<std::pair<std::string, std::shared_ptr<Tunnel>>> tunnels;
  {
    const std::lock_guard lock(mutex_);
    tunnels = tunnels_;
  }
  std::vector<api::SourceInfo> sources;
  for (const auto& [id, tunnel] : tunnels) {
    sources.push_back(api::SourceInfo{.id = id, .remote = remote_info(*tunnel)});
  }
  return sources;
}

std::expected<api::Opened, api::SourceRefusal> SshSources::open(std::string_view host,
                                                                std::string_view path) {
  if (!options_.enabled) {
    return std::unexpected(refusal(api::SourceError::not_supported, "this server opens no host"));
  }
  if (!ssh::valid_host(host)) {
    return std::unexpected(refusal(api::SourceError::bad_host,
                                   "a host has 1 to 255 of A-Z a-z 0-9 . _ : @ -, at most one @, "
                                   "and does not start with -"));
  }
  if (path.empty()) path = "~";
  if (!ssh::valid_remote_path(path)) {
    return std::unexpected(refusal(api::SourceError::bad_parameter,
                                   "'path' must be ~, start with ~/ or /, and have no control "
                                   "character"));
  }
  const std::string id = ssh::tree_id(host, path);
  const std::lock_guard lock(mutex_);
  if (closed_) {
    return std::unexpected(refusal(api::SourceError::not_supported, "the server is stopping"));
  }
  for (const auto& entry : tunnels_) {
    if (entry.first == id) return api::Opened{.id = id, .created = false};
  }
  if (tunnels_.size() >= kMaxHosts) {
    return std::unexpected(
        refusal(api::SourceError::too_many, std::format("at most {} hosts are open", kMaxHosts)));
  }
  fs::path socket;
  if constexpr (!os::kFeatures.ssh_stream) {
    const std::optional<fs::path> home =
        options_.home ? options_.home : home_folder().transform([](auto h) { return fs::path(h); });
    if (!home) {
      return std::unexpected(refusal(api::SourceError::failed, "this server has no home folder"));
    }
    // close() releases the tree id before the old monitor joins and removes its socket.
    // A replacement may already be forwarding by then, even in the same process.
    static std::atomic<std::uint64_t> next_socket{0};
    const auto serial = next_socket.fetch_add(1, std::memory_order_relaxed);
    auto path_for_socket =
        socket_path(*home, std::format("{}.{}.{:x}.sock", id, os::process_id(), serial));
    if (!path_for_socket)
      return std::unexpected(refusal(api::SourceError::failed, path_for_socket.error()));
    socket = std::move(*path_for_socket);
  }
  TunnelOptions tunnel{
      .host = std::string(host),
      .path = std::string(path),
      .ssh = options_.ssh.value_or(default_ssh_program()),
      .socket = std::move(socket),
      .allow_delete = options_.allow_delete && options_.confirmation != nullptr,
      .confirmation = options_.allow_delete ? options_.confirmation : nullptr,
      .times = options_.times,
      .remote_port = options_.remote_port,
      .log = options_.log,
      .install = options_.install,
      .launch_monitor = options_.launch_monitor,
  };
  try {
    tunnels_.emplace_back(id, std::make_shared<Tunnel>(std::move(tunnel)));
  } catch (const std::system_error&) {
    return std::unexpected(refusal(api::SourceError::failed, "the SSH session could not start"));
  }
  return api::Opened{.id = id, .created = true};
}

std::expected<void, api::SourceRefusal> SshSources::close(std::string_view id) {
  std::shared_ptr<Tunnel> tunnel;
  {
    const std::lock_guard lock(mutex_);
    const auto it = std::ranges::find(
        tunnels_, id, [](const auto& entry) { return std::string_view(entry.first); });
    if (it == tunnels_.end()) {
      return std::unexpected(refusal(api::SourceError::no_tree, "no open tree has this id"));
    }
    tunnel = std::move(it->second);
    tunnels_.erase(it);
  }
  tunnel->close();
  return {};
}

void SshSources::close_all() {
  std::vector<std::pair<std::string, std::shared_ptr<Tunnel>>> tunnels;
  {
    const std::lock_guard lock(mutex_);
    closed_ = true;
    tunnels.swap(tunnels_);
  }
  // Shutdown must also work if no new thread can be created.
  for (auto& entry : tunnels) entry.second->request_close();
  for (auto& entry : tunnels) entry.second->close();
}

std::expected<void, api::SourceRefusal> SshSources::reconnect(std::string_view id) {
  const auto tunnel = find(id);
  if (!tunnel) {
    return std::unexpected(refusal(api::SourceError::no_tree, "no open tree has this id"));
  }
  try {
    if (!tunnel->reconnect())
      return std::unexpected(
          refusal(api::SourceError::connected, "the host is connected or connecting"));
  } catch (const std::system_error&) {
    return std::unexpected(refusal(api::SourceError::failed, "the SSH session could not start"));
  }
  return {};
}

std::optional<api::RemoteInfo> SshSources::remote(std::string_view id) const {
  const auto tunnel = find(id);
  if (!tunnel) return std::nullopt;
  return remote_info(*tunnel);
}

api::Response SshSources::pass(std::string_view id, std::string_view route,
                               const api::Request& request) {
  const auto tunnel = find(id);
  if (!tunnel) return api::error(404, "no_tree", "no open tree has this id");
  const auto endpoint = tunnel->endpoint();
  if (!endpoint) return api::error(502, "remote_down", "the host is not connected");
  if constexpr (os::kFeatures.ssh_stream) {
    if (request.param("token") || request.param("confirm") || request.param("allow_delete"))
      return api::error(400, "bad_parameter",
                        "credentials and confirmation are not tree parameters");
  }
  const auto target = remote_target(route, request.params);
  if (!target) return api::error(400, "bad_parameter", target.error());
  auto answer = endpoint->forward
                    ? endpoint->forward(route, request)
                    : http::socket_request(endpoint->socket,
                                           {.method = request.method,
                                            .target = *target,
                                            .host = std::format("127.0.0.1:{}", endpoint->port),
                                            .token = endpoint->token});
  if (!answer) {
    switch (answer.error()) {
      case http::SocketError::timeout:
        return api::error(502, "remote_timeout", "the host did not answer in 30 s");
      case http::SocketError::down:
        return api::error(502, "remote_down", "the connection to the host is closed");
      case http::SocketError::too_large:
      case http::SocketError::bad_answer:
        return api::error(502, "remote_bad_answer", "the host gave an answer that is not JSON");
    }
  }
  if (!answer->body.empty() && !answer->content_type.starts_with("application/json")) {
    return api::error(502, "remote_bad_answer", "the host gave an answer that is not JSON");
  }
  api::Response response{.status = answer->status};
  if (!answer->body.empty()) {
    response.content_type = "application/json; charset=utf-8";
    response.body = std::move(answer->body);
  }
  if (answer->retry_after && digits(*answer->retry_after)) {
    response.headers.emplace_back("Retry-After", *answer->retry_after);
  }
  return response;
}

std::vector<std::string> SshSources::host_names() const {
  if (options_.home) return ssh::config_host_names(*options_.home);
  const auto home = os::kFeatures.ssh_stream ? os::home_directory() : home_folder();
  if (!home) return {};
  return ssh::config_host_names(*home);
}

}  // namespace maior::server
