#include <httplib.h>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>

#include "removal/serial_confirmation.h"
#include "scan/os.h"
#include "server/map_server.h"
#include "server/system.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/temp_dir.h"
#include "support/wait.h"

namespace maior::server {
namespace {

using namespace std::chrono_literals;
namespace fs = std::filesystem;

struct Host {
  std::string prefix;
  fs::path root;
  std::string id;
};

std::uint64_t number(const JsonValue& body, std::string_view key) {
  JsonFields fields(&body);
  const auto found = fields.count(key);
  REQUIRE(fields.ok());
  return found;
}

// Three distinct generated trees with the same names. Only the test confirmation answers.
struct Page {
  explicit Page(std::optional<removal::Answer> answer) : guard(temp.path()) {
    test::write_text(home / "stream-test", "1");
    test::write_text(home / ".ssh" / "config", "Host east west *.ignored !other\n");
    for (const auto* host : {"local", "east", "west"}) {
      test::write_text(home / host / "test-only", "synthetic");
      test::write_text(home / host / "files" / "single.txt", host);
      test::write_text(home / host / "files" / "cache" / "first.txt", host);
      test::write_text(home / host / "files" / "cache" / "keep.txt", host);
    }
    MapServerOptions options{
        .root = local.root.generic_string(),
        .scan = disk_scanner(2),
        .ssh = {.enabled = os::kFeatures.ssh_sources, .ssh = FAKE_SSH_STREAM, .home = home}};
    options.ssh.times.stop = 500ms;
    options.ssh.times.kill = 300ms;
    options.ssh.times.retry = {100ms, 100ms, 100ms};
    if (answer) {
      fake = std::make_shared<test::FakeConfirmation>(*answer);
      const auto confirm = std::make_shared<removal::SerialConfirmation>(fake);
      options.ssh.allow_delete = true;
      options.ssh.confirmation = confirm;
      options.deletion =
          DeleteOptions{.confirmation = confirm, .home = (home / "local").generic_string()};
    }
    auto started = MapServer::start(std::move(options));
    REQUIRE(started);
    server = std::move(*started);
    server->service().wait_until_idle();
    client.emplace("127.0.0.1", server->port());
    auth = {{"X-Maior-Token", server->token()}};
  }

  JsonValue checked(httplib::Result response, int status) {
    REQUIRE(response);
    INFO(response->body);
    REQUIRE(response->status == status);
    if (status == 204) return {};
    return test::json(*response);
  }

  JsonValue get(const std::string& path, const httplib::Params& params = {}) {
    return checked(client->Get(path, params, auth), 200);
  }

  JsonValue post(const std::string& path, int status) {
    return checked(client->Post(path, auth, "", "text/plain"), status);
  }

  Host open(const std::string& host) {
    const auto body = post("/api/v1/sources/open?kind=ssh&host=" + host + "&path=/remote", 200);
    const auto id = JsonFields(&body).text("id");
    REQUIRE(!id.empty());
    Host result{.prefix = "/api/v1/trees/" + id + "/", .root = home / host / "files", .id = id};
    REQUIRE(reaches(result, "status", "ready"));
    const auto status = get(result.prefix + "status");
    CHECK(JsonFields(status.find("remote")).text("host") == host);
    CHECK(JsonFields(&status).text("root_path") == result.root.generic_string());
    CHECK(JsonFields(&status).boolean("delete_enabled") == bool(fake));
    return result;
  }

  bool reaches(const Host& selected, const std::string& route, std::string_view state) {
    return test::wait_until(
        [&] {
          const auto status = client->Get(selected.prefix + route, auth);
          if (!status || status->status != 200) return false;
          const auto body = test::json(*status);
          return JsonFields(&body).text("state") == state;
        },
        5s);
  }

  JsonValue resolve(const Host& host, const std::string& path) {
    return get(host.prefix + "resolve", {{"path", (host.root / path).generic_string()}});
  }

  std::string single(const Host& host) {
    const auto node = resolve(host, "single.txt");
    return std::format("{}delete?id={}&scan={}", host.prefix, number(node, "id"),
                       number(node, "scan_id"));
  }

  std::string marked(const Host& host) {
    const auto initial = get(host.prefix + "set");
    const auto scan = number(initial, "scan_id");
    const auto edit = [&](std::string_view operation, const std::string& path,
                          std::uint64_t revision) {
      const auto node = resolve(host, path);
      const auto target = std::format("{}set/{}?scan={}&id={}&revision={}", host.prefix, operation,
                                      scan, number(node, "id"), revision);
      return number(post(target, 200), "revision");
    };
    const auto marked = edit("add", "cache", number(initial, "revision"));
    const auto excluded = edit("keep", "cache/keep.txt", marked);
    const auto prefix = std::format("{}set/delete?scan={}&revision=", host.prefix, scan);
    const auto refused = post(prefix + std::to_string(marked), 409);
    CHECK(JsonFields(&refused).text("error") == "stale_revision");
    CHECK(fake->asked_sets().empty());
    return prefix + std::to_string(excluded);
  }

  test::TempDir temp;
  test::TempHome guard;
  const fs::path home = fs::canonical(temp.path());
  const Host local{.prefix = "/api/v1/", .root = home / "local" / "files"};
  std::shared_ptr<test::FakeConfirmation> fake;
  std::unique_ptr<MapServer> server;
  std::optional<httplib::Client> client;
  httplib::Headers auth;
};

TEST_CASE("a Windows page discovers configured hosts and cannot enable remote deletion") {
  Page page(std::nullopt);
  const auto local = page.get("/api/v1/status");
  CHECK(JsonFields(&local).boolean("ssh_sources"));
  const auto names = page.get("/api/v1/ssh/hosts");
  const auto* hosts = names.find("hosts");
  REQUIRE(hosts);
  REQUIRE(hosts->array());
  REQUIRE(hosts->array()->size() == 2);
  CHECK(JsonFields(&hosts->array()->front()).text("name") == "east");
  CHECK_FALSE(fs::exists(page.home / "east" / "pid"));
  const auto host = page.open("east");
  const auto denied = page.post(page.single(host), 403);
  CHECK(JsonFields(&denied).text("error") == "delete_off");
  page.post(host.prefix + "set/delete?scan=1&revision=1", 403);
  page.post(host.prefix + "confirm?answer=remove", 404);
  page.post(host.prefix + "reveal?id=0", 501);
  CHECK(test::read_text(host.root / "single.txt") == "east");
}

TEST_CASE("two SSH trees remove only the explicitly confirmed remote targets") {
  Page page(removal::Answer::remove);
  const auto east = page.open("east");
  const auto west = page.open("west");
  REQUIRE(east.id != west.id);
  const auto single = page.single(east);
  const auto set = page.marked(west);
  page.post(single, 202);
  REQUIRE(page.reaches(east, "delete", "done"));
  const auto items = page.fake->asked();
  REQUIRE(items.size() == 1);
  CHECK(items[0].host == "east");
  CHECK(items[0].path == (east.root / "single.txt").generic_string());
  CHECK_FALSE(fs::exists(east.root / "single.txt"));
  CHECK(test::read_text(west.root / "single.txt") == "west");
  CHECK(test::read_text(page.local.root / "single.txt") == "local");
  page.post(set, 202);
  REQUIRE(page.reaches(west, "set/delete", "done"));
  const auto sets = page.fake->asked_sets();
  REQUIRE(sets.size() == 1);
  CHECK(sets[0].host == "west");
  CHECK(sets[0].kept == 1);
  REQUIRE(sets[0].largest.size() == 1);
  CHECK(sets[0].largest[0].path == (west.root / "cache").generic_string());
  CHECK_FALSE(fs::exists(west.root / "cache" / "first.txt"));
  CHECK(test::read_text(west.root / "cache" / "keep.txt") == "west");
  CHECK(test::read_text(east.root / "cache" / "first.txt") == "east");
  CHECK(test::read_text(page.local.root / "cache" / "first.txt") == "local");

  page.post("/api/v1/sources/close?source=" + east.id, 204);
  const auto gone = page.post(single, 404);
  CHECK(JsonFields(&gone).text("error") == "no_tree");
  CHECK(page.fake->asked().size() == 1);
  CHECK(test::read_text(page.local.root / "single.txt") == "local");
  CHECK(page.reaches(west, "status", "ready"));
}

TEST_CASE("local and SSH prompts share one confirmation and cancellation keeps both trees") {
  Page page(removal::Answer::keep);
  const auto host = page.open("east");
  page.fake->hold();
  page.post(page.single(page.local), 202);
  REQUIRE(test::wait_until([&] { return page.fake->asked().size() == 1; }, 2s));
  page.post(page.marked(host), 202);
  REQUIRE(page.reaches(host, "set/delete", "confirming"));
  CHECK(page.fake->asked_sets().empty());
  page.fake->let_go();
  REQUIRE(page.reaches(page.local, "delete", "cancelled"));
  REQUIRE(page.reaches(host, "set/delete", "cancelled"));
  const auto questions = page.fake->asked_sets();
  REQUIRE(questions.size() == 1);
  CHECK(questions.front().host == "east");
  CHECK(questions.front().kept == 1);
  CHECK(test::read_text(page.local.root / "single.txt") == "local");
  CHECK(test::read_text(host.root / "cache" / "first.txt") == "east");
  CHECK(test::read_text(host.root / "cache" / "keep.txt") == "east");
}

TEST_CASE(
    "disconnect before SSH consent cancels the dialog and no write reaches the next session") {
  Page page(removal::Answer::remove);
  const auto host = page.open("east");
  page.fake->hold();
  page.post(page.single(host), 202);
  REQUIRE(test::wait_until([&] { return page.fake->asked().size() == 1; }, 2s));
  page.post(host.prefix + "confirm?answer=remove", 404);
  page.post(host.prefix + "delete?confirm=remove", 400);
  const auto first = test::read_text(page.home / "east" / "pid");
  test::write_text(page.home / "east" / "disconnect", "1");
  REQUIRE(test::wait_until(
      [&] {
        const auto now = test::read_text(page.home / "east" / "pid");
        return !now.empty() && now != first;
      },
      4s));
  REQUIRE(page.reaches(host, "status", "ready"));
  page.fake->let_go();
  CHECK(page.reaches(host, "delete", "idle"));
  CHECK(page.fake->asked().size() == 1);
  CHECK(test::read_text(host.root / "single.txt") == "east");
  CHECK(test::read_text(page.local.root / "single.txt") == "local");
}

}  // namespace
}  // namespace maior::server
