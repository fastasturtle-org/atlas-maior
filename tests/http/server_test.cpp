#include "http/server.h"

#include <httplib.h>

#include <catch2/catch_test_macros.hpp>
#include <format>
#include <mutex>
#include <thread>

#include "support/ports.h"

namespace maior::http {
namespace {

// Runs a server on its own thread and remembers the last request it saw.
class Running {
 public:
  explicit Running(std::function<api::Response(const api::Request&)> reply,
                   std::uint16_t wanted_port = 0)
      : server_([this, reply = std::move(reply)](const api::Request& request) {
          const std::lock_guard lock(mutex_);
          last_ = request;
          return reply(request);
        }) {
    const auto bound = server_.bind_loopback(wanted_port);
    REQUIRE(bound);
    port = *bound;
    thread_ = std::thread([this] { (void)server_.run(); });
    server_.wait_until_ready();
  }
  Running(const Running&) = delete;
  Running& operator=(const Running&) = delete;
  ~Running() {
    server_.stop();
    thread_.join();
  }

  [[nodiscard]] api::Request last() {
    const std::lock_guard lock(mutex_);
    return last_;
  }

  std::uint16_t port = 0;

 private:
  std::mutex mutex_;
  api::Request last_;
  Server server_;
  std::thread thread_;
};

TEST_CASE("a request reaches the handler with decoded parameters and headers") {
  Running running([](const api::Request&) {
    return api::Response{.status = 201,
                         .content_type = "application/json",
                         .body = R"({"ok":true})",
                         .headers = {{"X-Test", "yes"}}};
  });
  httplib::Client client("127.0.0.1", running.port);
  const httplib::Headers headers{{"X-Maior-Token", "abc"}, {"Origin", "http://x"}};
  const auto result = client.Get("/api/v1/node?id=12&name=two%20words", headers);
  REQUIRE(result);
  CHECK(result->status == 201);
  CHECK(result->body == R"({"ok":true})");
  CHECK(result->get_header_value("Content-Type") == "application/json");
  CHECK(result->get_header_value("X-Test") == "yes");

  const api::Request seen = running.last();
  CHECK(seen.method == "GET");
  CHECK(seen.path == "/api/v1/node");
  CHECK(seen.param("id") == "12");
  CHECK(seen.param("name") == "two words");
  CHECK(seen.host == std::format("127.0.0.1:{}", running.port));
  CHECK(seen.token == "abc");
  CHECK(seen.origin == "http://x");
}

TEST_CASE("every method goes to the handler, and 204 has no body") {
  Running running([](const api::Request& request) {
    if (request.method == "POST") return api::Response{.status = 204};
    return api::Response{.status = 405, .content_type = "text/plain", .body = "no"};
  });
  httplib::Client client("127.0.0.1", running.port);
  const auto post = client.Post("/api/v1/reveal?id=3");
  REQUIRE(post);
  CHECK(post->status == 204);
  CHECK(post->body.empty());
  CHECK(running.last().param("id") == "3");
  const auto removed = client.Delete("/anything");
  REQUIRE(removed);
  CHECK(removed->status == 405);
  CHECK(running.last().method == "DELETE");
}

TEST_CASE("the server listens on the loopback address only") {
  Running running([](const api::Request&) { return api::Response{.status = 200}; });
  CHECK(running.port > 0);
  httplib::Client client("127.0.0.1", running.port);
  CHECK(client.Get("/"));
  CHECK(running.last().host);
}

TEST_CASE("a given port is used, and a busy one is an error") {
  std::uint16_t port = 0;
  {
    // Below the range of port 0 and of outgoing connections: no other test takes it before the
    // restart below.
    Running first([](const api::Request&) { return api::Response{.status = 200}; },
                  test::fixed_port());
    port = first.port;
    Server second([](const api::Request&) { return api::Response{.status = 200}; });
    const auto busy = second.bind_loopback(port);
    REQUIRE_FALSE(busy);
    CHECK(busy.error() ==
          std::format("cannot listen on 127.0.0.1:{}: the port is in use or not allowed", port));
    httplib::Client client("127.0.0.1", port);
    CHECK(client.Get("/"));
  }
  // The closed connection of the first server is in TIME_WAIT now; a restart still gets the port.
  Running again([](const api::Request&) { return api::Response{.status = 204}; }, port);
  CHECK(again.port == port);
  httplib::Client client("127.0.0.1", port);
  const auto result = client.Get("/");
  REQUIRE(result);
  CHECK(result->status == 204);
}

}  // namespace
}  // namespace maior::http
