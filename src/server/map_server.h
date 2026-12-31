#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>

#include "api/api.h"
#include "http/server.h"
#include "server/service.h"
#include "server/ssh_sources.h"
#include "util/web_origin.h"

namespace maior::server {

struct MapServerOptions {
  std::string root;  // an absolute path
  ScanFunction scan;
  RevealFunction reveal;
  VolumeFunction volume;
  std::span<const api::Asset> assets;
  std::uint16_t port = 0;            // 0: the system picks one
  std::optional<std::string> token;  // else a new random one
  // A local proxy in front of the server: the URL uses it and its requests are accepted.
  std::optional<WebOrigin> public_origin;
  std::optional<DeleteOptions> deletion;  // only with --allow-delete
  EstimateSources estimates;              // none: no estimate, and nothing is saved
  std::optional<CacheOptions> cache;
  std::optional<RuleSources> rules;   // none: no rules
  SshSourceOptions ssh;               // off unless enabled
  bool agent_review_enabled = false;  // only for an owner-checked local session
  http::QueueFactory http_queue;      // empty: the default HTTP worker pool
};

// The scan state, the API and the HTTP transport together. Starts the first scan and serves on
// its own threads until stop() or destruction.
class MapServer {
 public:
  [[nodiscard]] static std::expected<std::unique_ptr<MapServer>, std::string> start(
      MapServerOptions options);

  MapServer(const MapServer&) = delete;
  MapServer& operator=(const MapServer&) = delete;
  ~MapServer();

  // http://127.0.0.1:<port>/#token=<token>, or the public origin in place of 127.0.0.1:<port>
  [[nodiscard]] const std::string& url() const { return url_; }
  [[nodiscard]] std::uint16_t port() const { return port_; }
  [[nodiscard]] const std::string& token() const { return token_; }
  [[nodiscard]] Service& service() { return service_; }
  [[nodiscard]] SshSources& sources() { return sources_; }
  void note_client();
  [[nodiscard]] bool idle_for(std::chrono::seconds duration) const;

  // The hosts first, then the HTTP server.
  void stop();

 private:
  explicit MapServer(MapServerOptions options);

  std::string token_;
  Service service_;
  SshSources sources_;
  std::uint16_t port_ = 0;
  std::string url_;
  std::atomic<std::int64_t> last_client_{0};
  std::unique_ptr<api::Api> api_;
  http::Server http_;
};

}  // namespace maior::server
