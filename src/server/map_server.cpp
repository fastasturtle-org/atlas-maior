#include "server/map_server.h"

#include <format>
#include <system_error>
#include <utility>

namespace maior::server {

MapServer::MapServer(MapServerOptions options)
    : token_(options.token ? std::move(*options.token) : api::make_token()),
      service_(std::move(options.root), std::move(options.scan), std::move(options.reveal),
               std::move(options.volume), std::move(options.deletion), std::move(options.estimates),
               std::move(options.rules), std::move(options.cache), options.agent_review_enabled),
      sources_(std::move(options.ssh)),
      http_(
          [this](const api::Request& request) {
            auto result = api_->handle(request);
            if (request.path.starts_with("/api/") && result.status != 403) note_client();
            return result;
          },
          std::move(options.http_queue)) {
  note_client();
}

void MapServer::note_client() {
  last_client_.store(std::chrono::steady_clock::now().time_since_epoch().count(),
                     std::memory_order_relaxed);
}

bool MapServer::idle_for(std::chrono::seconds duration) const {
  const std::chrono::steady_clock::duration last(last_client_.load(std::memory_order_relaxed));
  return std::chrono::steady_clock::now().time_since_epoch() - last >= duration;
}

std::expected<std::unique_ptr<MapServer>, std::string> MapServer::start(
    MapServerOptions options) try {
  const std::uint16_t wanted_port = options.port;
  const std::span<const api::Asset> assets = options.assets;
  std::optional<WebOrigin> public_origin = options.public_origin;
  std::unique_ptr<MapServer> server(new MapServer(std::move(options)));
  const auto port = server->http_.bind_loopback(wanted_port);
  if (!port) return std::unexpected(port.error());
  server->port_ = *port;
  const std::string origin =
      public_origin ? public_origin->origin : std::format("http://127.0.0.1:{}", *port);
  server->url_ = std::format("{}/#token={}", origin, server->token_);
  server->api_ = std::make_unique<api::Api>(
      server->service_,
      api::AccessRules{
          .token = server->token_, .port = *port, .public_origin = std::move(public_origin)},
      assets, &server->sources_);
  server->service_.start_initial_scan();
  if (auto started = server->http_.start(); !started) return std::unexpected(started.error());
  return server;
} catch (const std::system_error& error) {
  return std::unexpected(std::format("could not start the map server: {}", error.what()));
}

MapServer::~MapServer() { stop(); }

void MapServer::stop() {
  sources_.close_all();
  http_.stop();
}

}  // namespace maior::server
