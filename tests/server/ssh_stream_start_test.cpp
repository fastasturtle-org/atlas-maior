#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include <system_error>
#include <utility>

#include "server/map_server.h"
#include "server/ssh_stream.h"
#include "support/sample_tree.h"

namespace maior::server {
namespace {

MapServerOptions host() {
  return {
      .root = "/r",
      .scan = [](const std::string&, ScanProgress&,
                 std::stop_token) -> std::expected<ScanOutcome, std::string> {
        return ScanOutcome{.tree = test::sample_tree()};
      },
  };
}

const std::string nonce(64, '0');
const std::string hello = std::string(stream::kHello) + nonce + '\n';

TEST_CASE("a failed SSH stream startup joins every worker without advertising readiness",
          "[startup]") {
  int started = 0;
  std::atomic<int> finished = 0;
  const auto launch = [&](WorkerTask run) {
    if (started == 2)
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    ++started;
    return std::jthread([&, run = std::move(run)](std::stop_token stop) {
      run(stop);
      ++finished;
    });
  };
  std::istringstream input(hello);
  std::string sent;
  const auto send = [&](std::string_view line) { sent += line; };
  CHECK_THROWS_AS(serve_ssh_stream(host(), input, send, launch), std::system_error);
  CHECK(started == 2);
  CHECK(finished.load() == started);
  CHECK(sent.empty());
}

TEST_CASE("the SSH stream publishes its greeting only after starting its workers", "[startup]") {
  int started = 0;
  const auto launch = [&](WorkerTask run) {
    ++started;
    return std::jthread(std::move(run));
  };
  int at_greeting = 0;
  std::string sent;
  const auto send = [&](std::string_view line) {
    at_greeting = started;
    sent += line;
  };
  std::istringstream input(hello);
  CHECK(serve_ssh_stream(host(), input, send, launch) == 0);
  CHECK(started > 0);
  CHECK(at_greeting == started);
  CHECK(sent == stream::greeting(nonce, false));
}

TEST_CASE("a failed SSH stream read unwinds a fully started host", "[startup]") {
  std::istringstream input(hello);
  input.exceptions(std::ios::failbit);
  std::string sent;
  const auto send = [&](std::string_view line) { sent += line; };
  CHECK_THROWS_AS(serve_ssh_stream(host(), input, send), std::ios_base::failure);
  CHECK(sent == stream::greeting(nonce, false));
}

}  // namespace
}  // namespace maior::server
