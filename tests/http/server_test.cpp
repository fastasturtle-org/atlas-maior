#include "http/server.h"

#include <httplib.h>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <format>
#include <future>
#include <mutex>

#include "support/ports.h"

namespace maior::http {
namespace {

using namespace std::chrono_literals;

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
    REQUIRE(server_.start());
  }
  Running(const Running&) = delete;
  Running& operator=(const Running&) = delete;

  [[nodiscard]] api::Request last() {
    const std::lock_guard lock(mutex_);
    return last_;
  }

  std::uint16_t port = 0;

 private:
  std::mutex mutex_;
  api::Request last_;
  Server server_;
};

TEST_CASE("a stopped HTTP binding fails startup and the same server can retry", "[startup]") {
  Server server([](const api::Request&) { return api::Response{.status = 204}; });
  const auto port = test::fixed_port();
  REQUIRE(server.bind_loopback(port));
  server.stop();
  CHECK_FALSE(server.start());
  REQUIRE(server.bind_loopback(port));
  REQUIRE(server.start());
  CHECK_FALSE(server.start());
  httplib::Client client("127.0.0.1", port);
  const auto answer = client.Get("/");
  REQUIRE(answer);
  CHECK(answer->status == 204);
}

TEST_CASE("an idle HTTP listener can stop immediately after each launch", "[startup]") {
  Server server([](const api::Request&) { return api::Response{}; },
                [] { return std::make_unique<httplib::ThreadPool>(1); });
  for (int i = 0; i < 12; ++i) {
    REQUIRE(server.bind_loopback());
    REQUIRE(server.start());
    server.stop();
  }
}

TEST_CASE("HTTP stop cuts off incoming requests before joining busy workers", "[startup]") {
  std::promise<void> entered;
  std::promise<void> release;
  auto gate = release.get_future();
  Server server(
      [&](const api::Request& request) {
        if (request.path == "/hold") {
          entered.set_value();
          gate.wait_for(8s);
        }
        return api::Response{.status = 204};
      },
      [] { return std::make_unique<httplib::ThreadPool>(2); });
  const auto port = server.bind_loopback();
  REQUIRE(port);
  REQUIRE(server.start());
  auto held = std::async(std::launch::async, [&] {
    httplib::Client client("127.0.0.1", *port);
    return client.Get("/hold");
  });
  const auto handler = entered.get_future().wait_for(2s);

  // Keep the other worker busy with fresh connections until the listener closes.
  std::promise<void> busy;
  auto incoming = std::async(std::launch::async, [&] {
    httplib::Client client("127.0.0.1", *port);
    client.set_connection_timeout(0, 250000);
    // A connection left in the backlog until /hold completes must fail the refusal check.
    client.set_read_timeout(4);
    const auto deadline = std::chrono::steady_clock::now() + 6s;
    for (int i = 0; std::chrono::steady_clock::now() < deadline; ++i) {
      if (!client.Get("/ping")) return true;
      if (i == 4) busy.set_value();
    }
    return false;
  });
  const auto serving = busy.get_future().wait_for(2s);
  auto stopped = std::async(std::launch::async, [&] { server.stop(); });
  const auto refused = incoming.wait_for(2s);
  const auto joining = stopped.wait_for(0s);
  release.set_value();
  stopped.get();

  REQUIRE(handler == std::future_status::ready);
  REQUIRE(serving == std::future_status::ready);
  CHECK(refused == std::future_status::ready);
  CHECK(incoming.get());
  CHECK(joining == std::future_status::timeout);
  const auto answer = held.get();
  REQUIRE(answer);
  CHECK(answer->status == 204);
}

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
