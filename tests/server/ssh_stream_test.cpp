#include "server/ssh_stream.h"

#include <httplib.h>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <future>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>

#include "scan/os.h"
#include "server/map_server.h"
#include "server/ssh_sources.h"
#include "server/system.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/ports.h"
#include "support/temp_dir.h"
#include "support/wait.h"

namespace maior::server {
namespace {

using namespace std::chrono_literals;
namespace fs = std::filesystem;

struct Fixture {
  Fixture() : guard(home.path()) {
    test::write_text(home.path() / "stream-test", "1");
    options.home = home.path();
    options.ssh = FAKE_SSH_STREAM;
    options.enabled = true;
    options.times.url = 3s;
    options.times.stop = 200ms;
    options.times.kill = 300ms;
    options.times.retry = {50ms, 50ms, 50ms};
    options.log = [&](std::string_view line) {
      const std::lock_guard lock(mutex);
      log += line;
    };
  }

  static std::string start(SshSources& sources, const std::string& host,
                           std::string_view state = "ready") {
    const auto opened = sources.open(host, "/remote");
    REQUIRE(opened);
    const bool reached = test::wait_until(
        [&] {
          const auto now = sources.remote(opened->id);
          return now && (now->state == state || now->state == "failed");
        },
        6s);
    const auto now = sources.remote(opened->id);
    REQUIRE(now);
    INFO(now->message.value_or("no message"));
    REQUIRE(reached);
    REQUIRE(now->state == state);
    return opened->id;
  }

  int pid(const fs::path& path) const {
    const auto file = home.path() / path;
    REQUIRE(test::wait_until([&] { return !test::read_text(file).empty(); }, 2s));
    return std::stoi(test::read_text(file));
  }

  test::TempDir home;
  test::TempHome guard;
  SshSourceOptions options;
  std::mutex mutex;
  std::string log;
};

TEST_CASE("the SSH stream sends only tree calls and never the browser credentials") {
  const api::Request request{.method = "GET",
                             .path = "/api/v1/trees/h-0000000000/status",
                             .params = {{"path", "a\nconfirm 0123456789abcdef remove"}},
                             .host = "local-sentinel",
                             .origin = "local-sentinel",
                             .token = "local-sentinel"};
  const auto line = stream::call(8, "resolve", request);
  REQUIRE(line);
  CHECK_FALSE(line->contains("local-sentinel"));
  CHECK_FALSE(line->contains("h-0000000000"));
  CHECK_FALSE(line->contains('\n'));
  for (const auto* route :
       {"ssh/hosts", "sources", "sources/open", "sources/close", "groups", "reveal", "../status",
        "status?token=x", "trees/other/status", "confirm"})
    CHECK_FALSE(stream::call(9, route, request));
  CHECK_FALSE(stream::call(9, "status", {.method = "POST"}));
  const auto mount = stream::call(
      9, "scan/mount",
      {.method = "POST", .params = {{"scan", "1"}, {"id", "2"}, {"map_instance", "host-map"}}});
  REQUIRE(mount);
  CHECK(mount->contains(R"(["map_instance","host-map"])"));
  CHECK_FALSE(stream::call(9, "scan/mount", {.method = "GET"}));
  for (const auto* route : {"delete", "set/delete"}) {
    const auto tagged = stream::call(10, route, {.method = "POST", .params = {{"attempt", "314"}}});
    REQUIRE(tagged);
    CHECK(tagged->contains(R"(["attempt","314"])"));
    CHECK_FALSE(stream::call(
        11, route, {.method = "POST", .params = {{"attempt", "314"}, {"confirm", "yes"}}}));
  }
  CHECK_FALSE(
      stream::call(9, "set/mark-drive-folder",
                   {.method = "POST", .params = {{"scan", "1"}, {"id", "2"}, {"revision", "3"}}}));
  for (const auto* name : {"token", "confirm", "allow_delete"})
    CHECK_FALSE(stream::call(9, "status", {.method = "GET", .params = {{name, "yes"}}}));
  CHECK_FALSE(
      stream::call(9, "status", {.method = "GET", .params = {{"q", std::string(8192, 'x')}}}));
  const auto mask = "10000-" + std::string(2500, 'f');
  const auto selection = stream::call(
      12, "set/remove", {.method = "POST", .params = {{"selection", mask}, {"revision", "7"}}});
  REQUIRE(selection);
  CHECK(selection->contains(mask));
  CHECK_FALSE(stream::reply("maior-reply 9 200 - <html>"));
  CHECK_FALSE(stream::reply("maior-reply 9 200 4\r\nHeader: 1 {}"));
  CHECK_FALSE(stream::reply("maior-reply 9 204 - {}"));
  const auto response = stream::reply(R"(maior-reply 9 409 2 {"error":"stale_revision"})");
  REQUIRE(response);
  CHECK(response->answer.retry_after == "2");
  CHECK(response->answer.status == 409);
}

TEST_CASE("the host rejects non-tree routes, duplicate ids and incomplete requests") {
  Fixture fixture;
  const auto hello = std::string(stream::kHello) + std::string(64, '0') + '\n';
  const auto call = *stream::call(7, "status", {.method = "GET"});
  for (const auto& input :
       {std::string("maior-ssh/2 unsupported\n"), hello + "confirm 0123456789abcdef remove\n",
        hello + "maior-call {\"id\":9,\"method\":\"GET\",\"route\":\"sources\",\"params\":[]}\n",
        hello + call + "\n" + call + "\n", hello + call,
        hello + std::string(stream::kMaxRequest + 1, '?') + "\n"}) {
    std::istringstream source(input);
    CHECK(serve_ssh_stream({.root = fixture.home.path().generic_string(), .scan = disk_scanner(1)},
                           source, [](std::string_view) {}) == 2);
  }
}

TEST_CASE("a real host API works past a banner without a TCP forward or a token") {
  Fixture fixture;
  const auto root = fs::canonical(fixture.home.path()) / "tree" / "files";
  test::write_text(root / "test file", "a");
  httplib::Server occupied;
  std::atomic<int> requests = 0;
  occupied.set_pre_routing_handler([&](const httplib::Request&, httplib::Response&) {
    ++requests;
    return httplib::Server::HandlerResponse::Handled;
  });
  const auto port = test::fixed_port();
  REQUIRE(occupied.bind_to_port("127.0.0.1", port));
  std::jthread listener([&](std::stop_token stop) {
    const std::stop_callback stopped(stop, [&] { occupied.stop(); });
    occupied.listen_after_bind();
  });
  occupied.wait_until_ready();
  std::atomic<bool> asked = false;
  fixture.options.remote_port = [&] {
    asked = true;
    return port;
  };
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "tree");
  const auto status = [&] {
    return sources.pass(id, "status", {.method = "GET", .token = "local-sentinel"});
  };
  REQUIRE(test::wait_until([&] { return status().body.contains(R"("state":"ready")"); }, 3s));
  const auto body = status().body;
  CHECK(body.contains(R"("ssh_sources":false)"));
  CHECK(body.contains(R"("delete_enabled":false)"));
  CHECK_FALSE(body.contains("sentinel"));
  const auto file =
      sources.pass(id, "resolve",
                   {.method = "GET", .params = {{"path", (root / "test file").generic_string()}}});
  CHECK(file.status == 200);
  CHECK(file.body.contains("test file"));
  CHECK(sources.pass(id, "delete", {.method = "POST"}).status == 403);
  REQUIRE(sources.close(id));
  CHECK_FALSE(fixture.log.contains("sentinel"));
  CHECK_FALSE(asked.load());
  CHECK(requests.load() == 0);
  CHECK_FALSE(fs::exists(fixture.home.path() / ".local"));
}

TEST_CASE("SSH errors are classified without showing diagnostics or login text") {
  Fixture fixture;
  for (const auto [host, reason] : {std::pair{"auth", "auth"},
                                    {"key", "host_key"},
                                    {"version", "version"},
                                    {"old", "version"},
                                    {"missing", "missing"},
                                    {"wrong", "unreachable"},
                                    {"unreachable", "unreachable"},
                                    {"slow", "timeout"}}) {
    INFO(host);
    if (std::string_view(host) == "slow") fixture.options.times.url = 250ms;
    SshSources sources(fixture.options);
    const auto id = fixture.start(sources, host, "failed");
    const auto info = sources.remote(id);
    REQUIRE(info);
    CHECK(info->problem == reason);
    CHECK_FALSE(info->message.value_or("").contains("sentinel"));
    CHECK(sources.pass(id, "status", {.method = "GET"}).status == 502);
    REQUIRE(sources.close(id));
    CHECK_FALSE(fixture.log.contains("sentinel"));
  }
}

TEST_CASE("a fresh Linux host installs once and returns to the same map automatically") {
  Fixture fixture;
  std::atomic<int> installs = 0;
  fixture.options.install = [&](const std::string& ssh, const std::string& host,
                                std::stop_token) -> std::expected<void, std::string> {
    ++installs;
    if (ssh != FAKE_SSH_STREAM || host != "fresh") return std::unexpected("wrong host");
    test::write_text(fixture.home.path() / host / "installed", "yes");
    return {};
  };
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "fresh");
  REQUIRE(sources.close(id));
  const auto again = fixture.start(sources, "fresh");
  CHECK(again == id);
  CHECK(installs == 1);
}

TEST_CASE("a failed host setup never loops or runs for an authentication error") {
  for (const std::string host : {"version", "missing", "key", "auth", "unreachable"}) {
    INFO(host);
    Fixture fixture;
    std::atomic<int> installs = 0;
    fixture.options.install = [&](const auto&, const auto&,
                                  std::stop_token) -> std::expected<void, std::string> {
      ++installs;
      if (host == "missing") return std::unexpected("Unsupported architecture");
      return {};  // The host will still report a different version.
    };
    SshSources sources(fixture.options);
    const auto id = fixture.start(sources, host, "failed");
    CHECK(installs == (host == "version" || host == "missing" ? 1 : 0));
    if (host == "missing") {
      const auto info = sources.remote(id);
      REQUIRE(info);
      CHECK(info->message == "Unsupported architecture");
      CHECK_FALSE(info->command);
    }
  }
}

TEST_CASE("closing a host during setup stops the installer and does not reconnect") {
  Fixture fixture;
  std::atomic<bool> cancelled = false;
  fixture.options.install = [&](const auto&, const auto&,
                                std::stop_token stop) -> std::expected<void, std::string> {
    const auto end = std::chrono::steady_clock::now() + 4s;
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < end)
      std::this_thread::sleep_for(5ms);
    cancelled = stop.stop_requested();
    return std::unexpected("Cancelled");
  };
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "missing", "installing");
  REQUIRE(sources.close(id));
  CHECK(cancelled);
  CHECK_FALSE(sources.remote(id));
}

TEST_CASE("stopping all hosts signals every monitor before waiting for any of them") {
  Fixture fixture;
  std::atomic<int> waiting = 0;
  std::atomic<int> stopped = 0;
  std::atomic<bool> timed_out = false;
  fixture.options.install = [&](const auto&, const auto&,
                                std::stop_token stop) -> std::expected<void, std::string> {
    ++waiting;
    if (!test::wait_until([&] { return stop.stop_requested(); }, 4s)) timed_out = true;
    ++stopped;
    if (!test::wait_until([&] { return stopped == 2; }, 2s)) timed_out = true;
    return std::unexpected("Stopped");
  };
  SshSources sources(fixture.options);
  REQUIRE(sources.open("missing", "/one"));
  REQUIRE(sources.open("version", "/two"));
  REQUIRE(test::wait_until([&] { return waiting == 2; }, 3s));
  sources.close_all();
  CHECK(stopped == 2);
  CHECK_FALSE(timed_out);
  CHECK(sources.list().empty());
  CHECK_FALSE(sources.open("fresh", "/three"));
  sources.close_all();
}

TEST_CASE("a failed Windows SSH monitor start keeps the session available for retry", "[startup]") {
  Fixture fixture;
  int starts = 0;
  fixture.options.launch_monitor = [&](WorkerTask task) {
    if (++starts == 2) return std::jthread{};
    return std::jthread(std::move(task));
  };
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "missing", "failed");
  const auto refused = sources.reconnect(id);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().error == api::SourceError::failed);
  CHECK(sources.remote(id)->state == "failed");
  REQUIRE(sources.reconnect(id));
  REQUIRE(test::wait_until([&] { return sources.remote(id)->state == "failed"; }, 3s));
  CHECK(starts == 3);
}

TEST_CASE("an SSH monitor failure unwinds the open pipes, then allows a manual reconnect") {
  Fixture fixture;
  std::atomic<bool> fail = true;
  fixture.options.log = [&](std::string_view message) {
    if (message.ends_with(": connected") && fail.exchange(false))
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again),
                              "private detail");
  };
  SshSources sources(fixture.options);
  const auto opened = sources.open("sample", "/remote");
  REQUIRE(opened);
  const auto& id = opened->id;
  REQUIRE(test::wait_until([&] { return sources.remote(id)->state == "failed"; }, 3s));
  const auto pid = fixture.pid("sample/pid");
  CHECK_FALSE(sources.remote(id)->message.value_or("").contains("private detail"));
  REQUIRE(test::wait_until([&] { return !os::process_alive(pid); }, 2s));
  CHECK(sources.pass(id, "node", {.method = "GET"}).status == 502);
  REQUIRE(sources.reconnect(id));
  REQUIRE(test::wait_until([&] { return sources.remote(id)->state == "ready"; }, 3s));
  CHECK(sources.pass(id, "status", {.method = "GET"}).status == 200);
  REQUIRE(sources.close(id));
}

TEST_CASE("missing Windows OpenSSH Client is distinct from a missing host helper") {
  Fixture fixture;
  fixture.options.ssh = (fixture.home.path() / "not-installed" / "ssh.exe").string();
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "east", "failed");
  const auto info = sources.remote(id);
  REQUIRE(info);
  CHECK(info->problem == "client_missing");
  CHECK(info->message->contains("Optional features"));
  CHECK_FALSE(info->command);
  REQUIRE(sources.reconnect(id));
  REQUIRE(test::wait_until([&] { return sources.remote(id)->state == "failed"; }, 2s));
}

TEST_CASE("Windows rejects unrequested, stale and wrong-kind approval events even with opt-in") {
  for (const auto* host : {"forged", "stale", "mismatch"}) {
    Fixture fixture;
    auto fake = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
    fixture.options.allow_delete = true;
    fixture.options.confirmation = fake;
    SshSources sources(fixture.options);
    const auto id = fixture.start(sources, host);
    const auto first = fixture.pid(fs::path(host) / "pid");
    if (std::string_view(host) == "forged")
      CHECK(sources.pass(id, "node", {.method = "GET"}).status == 502);
    else
      CHECK(sources
                .pass(id, std::string_view(host) == "stale" ? "delete" : "set/delete",
                      {.method = "POST"})
                .status == 202);
    REQUIRE(test::wait_until([&] { return !os::process_alive(first); }, 2s));
    REQUIRE(sources.close(id));
    CHECK(fake->asked().empty());
    CHECK(fake->asked_sets().empty());
  }
}

TEST_CASE("a remote confirmation timeout cancels the local prompt without sending consent") {
  Fixture fixture;
  auto fake = std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  fake->hold();
  fixture.options.allow_delete = true;
  fixture.options.confirmation = fake;
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "expired");
  const auto first = fixture.pid("expired/pid");
  REQUIRE(sources.pass(id, "delete", {.method = "POST"}).status == 202);
  REQUIRE(test::wait_until([&] { return fake->asked().size() == 1; }, 2s));
  // The fake emits an end event as the host would on timeout. Any answer ends the child.
  REQUIRE(sources.pass(id, "node", {.method = "GET"}).status == 200);
  fake->let_go();
  CHECK(sources.pass(id, "status", {.method = "GET"}).status == 200);
  CHECK(os::process_alive(first));
  CHECK(fake->asked().front().host == "expired");
}

TEST_CASE("out of order SSH replies reach their callers without leaking browser credentials") {
  Fixture fixture;
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "reverse");
  auto first = std::async(std::launch::async, [&] {
    return sources.pass(id, "node", {.method = "GET", .token = "local-sentinel"});
  });
  const auto second =
      sources.pass(id, "scan/cancel", {.method = "POST", .origin = "local-sentinel"});
  CHECK(first.get().body == R"({"route":"node"})");
  CHECK(second.body == R"({"route":"scan/cancel"})");
}

TEST_CASE("a dropped SSH write fails once and is not replayed after reconnect") {
  Fixture fixture;
  SshSources sources(fixture.options);
  const auto id = fixture.start(sources, "drop");
  const auto first = fixture.pid("drop/pid");
  const auto failed = sources.pass(id, "set/clear", {.method = "POST"});
  CHECK(failed.status == 502);
  REQUIRE(test::wait_until(
      [&] {
        return !os::process_alive(first) && sources.remote(id)->state == "ready" &&
               test::read_text(fixture.home.path() / "drop" / "pid") != std::to_string(first);
      },
      4s));
  CHECK(sources.pass(id, "status", {.method = "GET"}).status == 200);
  REQUIRE(sources.close(id));
  CHECK(test::read_text(fixture.home.path() / "drop" / "writes") == "set/clear\r\n");
}

TEST_CASE("an unmatched reply or unsolicited confirmation aborts a live connection") {
  for (const auto* host : {"invalid", "forged"}) {
    Fixture fixture;
    SshSources sources(fixture.options);
    const auto id = fixture.start(sources, host);
    const auto first = fixture.pid(fs::path(host) / "pid");
    const auto response = sources.pass(id, "node", {.method = "GET"});
    CHECK(response.status == 502);
    CHECK(response.body.contains("remote_bad_answer"));
    REQUIRE(test::wait_until([&] { return !os::process_alive(first); }, 3s));
  }
}

TEST_CASE("SSH timeouts and cancellation release simultaneous waiters and blocked writes") {
  for (const bool cancel : {false, true}) {
    Fixture fixture;
    fixture.options.times.request = cancel ? 20s : 250ms;
    SshSources sources(fixture.options);
    const auto id = fixture.start(sources, "full");
    const auto first = fixture.pid("full/pid");
    const auto read = [&] {
      return sources.pass(id, "resolve",
                          {.method = "GET", .params = {{"path", std::string(8000, 'x')}}});
    };
    auto a = std::async(std::launch::async, read);
    auto b = std::async(std::launch::async, read);
    if (cancel) {
      std::this_thread::sleep_for(50ms);
      REQUIRE(sources.close(id));
    }
    REQUIRE(a.wait_for(2s) == std::future_status::ready);
    REQUIRE(b.wait_for(2s) == std::future_status::ready);
    const auto expected = cancel ? "remote_down" : "remote_timeout";
    CHECK(a.get().body.contains(expected));
    CHECK(b.get().body.contains(expected));
    REQUIRE(test::wait_until([&] { return !os::process_alive(first); }, 2s));
  }
}

TEST_CASE("closing the SSH job stops stuck descendants and leaves another session intact") {
  Fixture fixture;
  SshSources sources(fixture.options);
  const auto other = fixture.start(sources, "other");
  const auto unrelated = fixture.pid("other/pid");
  const auto target = fixture.start(sources, "hold");
  const auto child = fixture.pid("hold/pid");
  const auto descendant = fixture.pid("descendant");
  REQUIRE(os::process_alive(descendant));
  const auto start = std::chrono::steady_clock::now();
  REQUIRE(sources.close(target));
  CHECK(std::chrono::steady_clock::now() - start < 2s);
  REQUIRE(test::wait_until(
      [&] { return !os::process_alive(child) && !os::process_alive(descendant); }, 2s));
  CHECK(os::process_alive(unrelated));
  CHECK(sources.pass(other, "status", {.method = "GET"}).status == 200);
}

}  // namespace
}  // namespace maior::server
