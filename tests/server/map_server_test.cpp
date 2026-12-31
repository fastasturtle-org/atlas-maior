#include "server/map_server.h"

#include <httplib.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <format>
#include <future>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "query/groups.h"
#include "server/web_assets.h"
#include "support/ports.h"
#include "support/sample_tree.h"
#include "util/json_value.h"

namespace maior::server {
namespace {

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;
using namespace std::chrono_literals;

ScanOutcome sample(const std::string&, ScanProgress&, std::stop_token) {
  return ScanOutcome{.tree = test::sample_tree()};
}

struct Env {
  explicit Env(std::optional<std::string> token = std::nullopt,
               std::optional<WebOrigin> public_origin = std::nullopt) {
    auto started = MapServer::start({
        .root = "/r",
        .scan = sample,
        .reveal =
            [this](const std::string& path) {
              revealed.push_back(path);
              return true;
            },
        .assets = web_assets(),
        .token = std::move(token),
        .public_origin = std::move(public_origin),
    });
    REQUIRE(started);
    server = std::move(*started);
    server->service().wait_until_idle();
  }

  [[nodiscard]] httplib::Headers auth() const { return {{"X-Maior-Token", server->token()}}; }

  std::vector<std::string> revealed;
  std::unique_ptr<MapServer> server;
};

TEST_CASE("a map waits for the HTTP worker pool before publishing its URL", "[startup]") {
  std::promise<void> entered;
  std::promise<void> release;
  auto gate = release.get_future();
  auto started = std::async(std::launch::async, [&] {
    auto server = MapServer::start({
        .root = "/r",
        .scan = sample,
        .http_queue =
            [&] {
              entered.set_value();
              gate.wait();
              return std::make_unique<httplib::ThreadPool>(1);
            },
    });
    return server ? std::move(*server) : nullptr;
  });
  const auto reached = entered.get_future().wait_for(3s);
  const auto before_pool = started.wait_for(100ms);
  release.set_value();
  const auto server = started.get();
  REQUIRE(reached == std::future_status::ready);
  CHECK(before_pool == std::future_status::timeout);
  REQUIRE(server);
  httplib::Client client("127.0.0.1", server->port());
  const httplib::Headers auth{{"X-Maior-Token", server->token()}};
  const auto status = client.Get("/api/v1/status", auth);
  REQUIRE(status);
  CHECK(status->status == 200);
}

TEST_CASE("a failed HTTP worker pool startup releases the map port for a retry", "[startup]") {
  const auto port = test::fixed_port();
  const auto failed = MapServer::start({
      .root = "/r",
      .scan = sample,
      .port = port,
      .http_queue = []() -> std::unique_ptr<httplib::TaskQueue> {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
      },
  });
  REQUIRE_FALSE(failed);
  CHECK_THAT(failed.error(), ContainsSubstring("HTTP"));
  const auto retry = MapServer::start({.root = "/r", .scan = sample, .port = port});
  REQUIRE(retry);
  CHECK((*retry)->port() == port);
}

TEST_CASE("the URL has the port and a token") {
  const Env env;
  CHECK_THAT(env.server->url(),
             StartsWith(std::format("http://127.0.0.1:{}/#token=", env.server->port())));
  CHECK(env.server->token().size() == 64);
  CHECK(env.server->url().ends_with(env.server->token()));
}

TEST_CASE("the build id in the status is the same in two starts") {
  const auto build_of = [] {
    const Env env;
    httplib::Client client("127.0.0.1", env.server->port());
    const auto status = client.Get("/api/v1/status", env.auth());
    REQUIRE(status);
    const auto json = parse_json(status->body);
    REQUIRE(json);
    return *json->find("build")->string();
  };
  const std::string first = build_of();
  CHECK(first.size() == 16);
  CHECK(build_of() == first);
  CHECK(first == api::build_id(web_assets()));
}

TEST_CASE("the API answers over HTTP with the token only") {
  const Env env;
  httplib::Client client("127.0.0.1", env.server->port());
  const auto denied = client.Get("/api/v1/status");
  REQUIRE(denied);
  CHECK(denied->status == 403);

  const auto status = client.Get("/api/v1/status", env.auth());
  REQUIRE(status);
  CHECK(status->status == 200);
  CHECK(status->get_header_value("Content-Type") == "application/json; charset=utf-8");
  CHECK(status->get_header_value("Cache-Control") == "no-store");
  const auto json = parse_json(status->body);
  REQUIRE(json);
  CHECK(*json->find("state")->string() == "ready");
  CHECK(json->find("scan_id")->number()->count == 1);

  const auto map =
      client.Get("/api/v1/treemap?id=0&w=1600&h=900&label_w=40&label_h=16", env.auth());
  REQUIRE(map);
  CHECK(map->status == 200);
  CHECK_THAT(map->body, ContainsSubstring(R"("labels":{"0":"/r")"));
}

TEST_CASE("the breakdown and the new treemap options answer over HTTP") {
  const Env env;
  httplib::Client client("127.0.0.1", env.server->port());
  const auto breakdown = client.Get("/api/v1/breakdown?id=0", env.auth());
  REQUIRE(breakdown);
  CHECK(breakdown->status == 200);
  const auto json = parse_json(breakdown->body);
  REQUIRE(json);
  CHECK(json->find("groups")->array()->size() == query::kGroupCount);
  CHECK(client.Get("/api/v1/breakdown?id=0")->status == 403);

  const auto map =
      client.Get("/api/v1/treemap?id=0&w=300&h=200&collapse=1&label_w=20&label_h=12", env.auth());
  REQUIRE(map);
  CHECK(map->status == 200);
  const auto body = parse_json(map->body);
  REQUIRE(body);
  CHECK(body->find("chains")->object() != nullptr);
  CHECK(body->find("values")->object()->size() == body->find("labels")->object()->size());
}

TEST_CASE("a foreign Host or Origin is refused over HTTP") {
  const Env env;
  httplib::Client client("127.0.0.1", env.server->port());
  httplib::Headers headers = env.auth();
  headers.emplace("Host", std::format("evil.example:{}", env.server->port()));
  const auto host = client.Get("/api/v1/status", headers);
  REQUIRE(host);
  CHECK(host->status == 403);

  httplib::Headers origin = env.auth();
  origin.emplace("Origin", "https://evil.example");
  const auto other = client.Get("/api/v1/status", origin);
  REQUIRE(other);
  CHECK(other->status == 403);
}

TEST_CASE("a given token and a public URL are used, and the proxy Host is accepted") {
  const std::string token(40, 'k');
  const Env env(token, parse_web_origin("http://maior.localhost:1355"));
  CHECK(env.server->token() == token);
  CHECK(env.server->url() == "http://maior.localhost:1355/#token=" + token);

  httplib::Client client("127.0.0.1", env.server->port());
  httplib::Headers proxied = env.auth();
  proxied.emplace("Host", "maior.localhost:1355");
  proxied.emplace("Origin", "http://maior.localhost:1355");
  const auto rescan = client.Post("/api/v1/rescan", proxied, "", "text/plain");
  REQUIRE(rescan);
  CHECK(rescan->status == 202);

  httplib::Headers other = env.auth();
  other.emplace("Host", "other.localhost:1355");
  const auto denied = client.Get("/api/v1/status", other);
  REQUIRE(denied);
  CHECK(denied->status == 403);
  CHECK(client.Get("/api/v1/status", env.auth())->status == 200);
}

TEST_CASE("the page needs no token") {
  const Env env;
  httplib::Client client("127.0.0.1", env.server->port());
  const auto page = client.Get("/");
  REQUIRE(page);
  CHECK(page->status == 200);
  CHECK(page->get_header_value("Content-Type") == "text/html; charset=utf-8");
  CHECK(page->get_header_value("Referrer-Policy") == "no-referrer");
  const std::string policy = page->get_header_value("Content-Security-Policy");
  for (const auto* directive : {"default-src 'none'", "script-src 'self'", "style-src 'self'",
                                "connect-src 'self'", "img-src 'self' data:", "base-uri 'none'",
                                "form-action 'none'", "frame-ancestors 'none'"}) {
    CHECK_THAT(policy, ContainsSubstring(directive));
  }
  CHECK_FALSE(policy.contains("unsafe-inline"));
  CHECK_FALSE(policy.contains("unsafe-eval"));
  CHECK_FALSE(page->body.contains(env.server->token()));
  CHECK_THAT(page->body, ContainsSubstring("<"));
}

TEST_CASE("the page icon answers over HTTP without the token") {
  const Env env;
  httplib::Client client("127.0.0.1", env.server->port());
  const auto ico = client.Get("/favicon.ico");
  const auto png = client.Get("/favicon-32.png");
  REQUIRE(ico);
  REQUIRE(png);
#if MAIOR_WEB
  CHECK(ico->status == 200);
  CHECK(ico->get_header_value("Content-Type") == "image/x-icon");
  CHECK(ico->body.starts_with(std::string("\0\0\1\0", 4)));
  CHECK(png->status == 200);
  CHECK(png->get_header_value("Content-Type") == "image/png");
  CHECK(png->body.starts_with("\x89PNG"));
  const auto page = client.Get("/");
  REQUIRE(page);
  CHECK_THAT(page->body, ContainsSubstring("favicon.ico"));
#else
  CHECK(ico->status == 404);
  CHECK(png->status == 404);
#endif
  CHECK(client.Get("/api/v1/status")->status == 403);
}

TEST_CASE("rescan and reveal over HTTP") {
  Env env;
  httplib::Client client("127.0.0.1", env.server->port());
  const auto rescan = client.Post("/api/v1/rescan", env.auth(), "", "text/plain");
  REQUIRE(rescan);
  CHECK(rescan->status == 202);
  env.server->service().wait_until_idle();
  const auto status = client.Get("/api/v1/status", env.auth());
  REQUIRE(status);
  CHECK(parse_json(status->body)->find("scan_id")->number()->count == 2);

  const auto reveal = client.Post("/api/v1/reveal?id=0", env.auth(), "", "text/plain");
  REQUIRE(reveal);
  CHECK(reveal->status == 204);
  CHECK(env.revealed == std::vector<std::string>{"/r"});
}

TEST_CASE("the built-in assets have an index page") {
  const auto assets = web_assets();
  const auto index = std::ranges::find(assets, std::string_view("index.html"), &api::Asset::path);
  REQUIRE(index != assets.end());
  const std::string page(index->bytes);
#if MAIOR_WEB
  CHECK_THAT(page, ContainsSubstring("app.js"));
  CHECK(std::ranges::find(assets, std::string_view("app.js"), &api::Asset::path) != assets.end());
#else
  CHECK_THAT(page, ContainsSubstring("MAIOR_WEB=OFF"));
  CHECK(std::ranges::find(assets, std::string_view("app.js"), &api::Asset::path) == assets.end());
#endif
}

}  // namespace
}  // namespace maior::server
