#include <httplib.h>
#include <signal.h>
#include <stdlib.h>

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <semaphore>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "removal/serial_confirmation.h"
#include "scan/os.h"
#include "server/map_server.h"
#include "server/system.h"
#include "server/web_assets.h"
#include "ssh/remote_command.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#if defined(__linux__)
#include "support/linux_mount.h"
#endif
#include "support/ports.h"
#include "support/sample_tree.h"
#include "support/temp_dir.h"
#include "support/wait.h"

// A fake ssh (tests/tools/fake_ssh.cpp) runs the remote command here, with a temp folder as the
// home of the host. The delete test deletes only in a temp folder that it made.
namespace maior::server {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

constexpr std::string_view kRemoteToken = "remote0token0remote0token0remote0token0x";

// Lines of the server log.
class Log {
 public:
  std::function<void(std::string_view)> sink() {
    return [this](std::string_view line) {
      const std::lock_guard lock(mutex_);
      text_ += line;
      text_ += '\n';
    };
  }
  std::string text() {
    const std::lock_guard lock(mutex_);
    return text_;
  }

 private:
  std::mutex mutex_;
  std::string text_;
};

// The stand-in for the server on the host: a JSON API on a port that the forward reaches.
class FakeRemote {
 public:
  struct Seen {
    std::string method;
    std::string target;
    std::string host;
    std::string token;
  };

  FakeRemote() {
    server_.set_pre_routing_handler(
        [this](const httplib::Request& request, httplib::Response& response) {
          {
            const std::lock_guard lock(mutex_);
            seen_.push_back({request.method, request.target, request.get_header_value("Host"),
                             request.get_header_value("X-Maior-Token")});
          }
          if (request.path == "/api/v1/status") {
            response.set_content(
                R"({"state":"ready","root_path":"/home/remote","build":"remote-build","n":1})",
                "application/json");
          } else if (request.path == "/api/v1/node" && html) {
            response.set_content("<html>hi</html>", "text/html");
          } else if (request.path == "/api/v1/node") {
            response.set_content(
                std::format(R"({{"id":{},"name":"from-host"}})", request.get_param_value("id")),
                "application/json");
          } else if (request.path == "/api/v1/scan/mount") {
            response.status = 202;
            response.set_content(R"({"started":true})", "application/json");
          } else if (request.path == "/api/v1/rescan") {
            response.status = 409;
            response.set_header("Retry-After", "3");
            response.set_header("X-Other", "no");
            response.set_content(R"({"error":"scan_running"})", "application/json");
          } else if (request.path == "/api/v1/set/clear") {
            response.status = 204;
          } else if (request.path == "/api/v1/set/delete") {
            response.status = 409;
            response.set_content(R"({"error":"stale_revision"})", "application/json");
          } else {
            response.status = 404;
            response.set_content(R"({"error":"not_found"})", "application/json");
          }
          return httplib::Server::HandlerResponse::Handled;
        });
    REQUIRE(server_.bind_to_port("127.0.0.1", port));
    thread_ = std::thread([this] { server_.listen_after_bind(); });
    server_.wait_until_ready();
  }
  ~FakeRemote() {
    server_.stop();
    thread_.join();
  }
  FakeRemote(const FakeRemote&) = delete;
  FakeRemote& operator=(const FakeRemote&) = delete;

  std::vector<Seen> seen() {
    const std::lock_guard lock(mutex_);
    return seen_;
  }

  std::uint16_t port = test::fixed_port();
  std::atomic<bool> html = false;

 private:
  httplib::Server server_;
  std::thread thread_;
  std::mutex mutex_;
  std::vector<Seen> seen_;
};

// The fake ssh and the home of the host.
struct Host {
  explicit Host(const char* mode = "run") {
    ::setenv("FAKE_SSH_RECORD", record.path().c_str(), 1);
    ::setenv("FAKE_SSH_HOME", home.path().c_str(), 1);
    ::setenv("FAKE_SSH_MODE", mode, 1);
  }
  ~Host() {
    ::unsetenv("FAKE_SSH_RECORD");
    ::unsetenv("FAKE_SSH_HOME");
    ::unsetenv("FAKE_SSH_MODE");
  }
  Host(const Host&) = delete;
  Host& operator=(const Host&) = delete;

  [[nodiscard]] fs::path binary() const { return home.path() / ssh::kRemoteBinary; }

  // A maior that prints the URL of the fake remote with its token, then waits for its input.
  void install_fake(std::string_view version = ssh::version_text(),
                    std::string_view after_url = "") const {
    test::write_script(binary(), std::format(R"(if [ "$1" = --version ]; then echo '{}'; exit 0; fi
printf '%s\n' "$@" > "$(dirname "$0")/serve-args"
port=
while [ $# -gt 0 ]; do [ "$1" = --port ] && port=$2; shift; done
echo "maior: before the URL" >&2
echo "http://127.0.0.1:$port/#token={}"
echo "maior: serving" >&2
echo "the token again: {}" >&2
{}
exec cat > "$(dirname "$0")/input"
)",
                                             version, kRemoteToken, kRemoteToken, after_url));
  }

  void install_real() const {
    fs::create_directories(binary().parent_path());
    fs::create_symlink(MAIOR_BINARY, binary());
  }

  [[nodiscard]] std::vector<std::string> args() const {
    std::vector<std::string> lines;
    std::string text = test::read_text(record.path() / "args");
    std::size_t start = 0;
    for (std::size_t end = 0; (end = text.find('\n', start)) != std::string::npos;
         start = end + 1) {
      lines.push_back(text.substr(start, end - start));
    }
    return lines;
  }
  [[nodiscard]] bool started() const { return fs::exists(record.path() / "args"); }
  [[nodiscard]] fs::path socket() const {
    const auto argv = args();
    const std::string& forward = argv.at(argv.size() - 4);
    return forward.substr(0, forward.rfind(":127.0.0.1:"));
  }
  // How many times the fake ssh has started.
  [[nodiscard]] std::size_t starts() const {
    if (!fs::exists(record.path() / "starts")) return 0;
    return static_cast<std::size_t>(
        std::ranges::count(test::read_text(record.path() / "starts"), '\n'));
  }
  // For the next start of the fake ssh.
  void set_mode(std::string_view mode) const { test::write_text(record.path() / "mode", mode); }
  [[nodiscard]] int pid() const { return std::stoi(test::read_text(record.path() / "pid")); }

  test::TempDir record;
  test::TempDir home;
};

// The local server with its sample tree and the SSH hosts.
struct Local {
  explicit Local(SshSourceOptions ssh = {}, bool enabled = true) : home_guard(home.path()) {
    ssh.enabled = enabled;
    ssh.ssh = FAKE_SSH;
    ssh.home = home.path();
    ssh.log = log.sink();
    if (ssh.times.stop == TunnelTimes{}.stop) ssh.times.stop = std::chrono::milliseconds(500);
    auto started = MapServer::start({
        .root = "/r",
        .scan = [](const std::string&, ScanProgress&,
                   std::stop_token) -> std::expected<ScanOutcome, std::string> {
          return ScanOutcome{.tree = test::sample_tree()};
        },
        .reveal = [](const std::string&) { return true; },
        .assets = web_assets(),
        .ssh = std::move(ssh),
    });
    REQUIRE(started);
    server = std::move(*started);
    server->service().wait_until_idle();
    client.emplace("127.0.0.1", server->port());
    auth = {{"X-Maior-Token", server->token()}};
  }

  httplib::Result get(const std::string& path, const httplib::Params& params = {}) {
    auto result = client->Get(path, params, auth);
    if (result) answers += result->body;
    return result;
  }
  httplib::Result post(const std::string& path) {
    auto result = client->Post(path, auth, "", "text/plain");
    if (result) answers += result->body;
    return result;
  }

  std::string open(const std::string& query) {
    const auto opened = post("/api/v1/sources/open?" + query);
    REQUIRE(opened);
    INFO(opened->body);
    REQUIRE(opened->status == 200);
    return *test::json(*opened).find("id")->string();
  }

  JsonValue remote(const std::string& id) {
    const auto status = get(std::format("/api/v1/trees/{}/status", id));
    REQUIRE(status);
    INFO(status->body);
    REQUIRE(status->status == 200);
    const JsonValue body = test::json(*status);
    REQUIRE(body.find("remote") != nullptr);
    return *body.find("remote");
  }

  std::string state(const std::string& id) { return *remote(id).find("state")->string(); }

  // A request in the moment that a tunnel drops may get 502.
  bool reaches(const std::string& id, std::string_view wanted) {
    return test::wait_until([&] {
      const auto status = get(std::format("/api/v1/trees/{}/status", id));
      if (!status || status->status != 200) return false;
      const JsonValue body = test::json(*status);
      const JsonValue* remote = body.find("remote");
      return remote != nullptr && *remote->find("state")->string() == wanted;
    });
  }

  test::TempDir home;
  test::TempHome home_guard;
  Log log;
  std::unique_ptr<MapServer> server;
  std::optional<httplib::Client> client;
  httplib::Headers auth;
  std::string answers;  // every body this test got
};

SshSourceOptions to(const FakeRemote& remote) {
  return SshSourceOptions{.remote_port = [port = remote.port] { return port; }};
}

TEST_CASE("an opened host runs ssh with the fixed options, the host after --, no token",
          "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(to(remote));
  const std::string id = local.open("kind=ssh&host=build-host");
  REQUIRE(local.reaches(id, "ready"));
  const std::vector<std::string> args = host.args();
  for (const char* option :
       {"BatchMode=yes", "StrictHostKeyChecking=yes", "ConnectTimeout=10", "ServerAliveInterval=15",
        "ServerAliveCountMax=3", "ExitOnForwardFailure=yes", "ControlPath=none", "ForwardAgent=no",
        "ForwardX11=no", "PermitLocalCommand=no", "StreamLocalBindUnlink=yes"}) {
    INFO(option);
    CHECK(std::ranges::count(args, option) == 1);
  }
  const auto separator = std::ranges::find(args, "--");
  REQUIRE(separator != args.end());
  CHECK(*(separator + 1) == "build-host");
  CHECK(separator + 3 == args.end());
  CHECK_FALSE(args.back().contains("--allow-delete"));
  CHECK(test::read_text(host.binary().parent_path() / "serve-args").contains("--exit-on-eof"));
  for (const std::string& arg : args) CHECK_FALSE(arg.contains(kRemoteToken));

  // The socket of the forward, in a private folder.
  const std::string forward = *(separator - 1);
  const fs::path socket = forward.substr(0, forward.rfind(":127.0.0.1:"));
  const fs::path folder = socket.parent_path();
  // A long home (the temp folder of macOS) moves the socket to /tmp/maior-<uid>.
  const fs::path run = local.home.path() / ".local/state/maior/run";
  const fs::path fallback = std::format("/tmp/maior-{}", os::user_id());
  CHECK((folder == run || folder == fallback));
  CHECK(test::has_mode(folder, fs::perms::owner_all));
  CHECK_THAT(socket.filename().string(), StartsWith(id));
  CHECK(fs::is_socket(socket));
}

TEST_CASE("a ready host passes tree routes on with its token and keeps the token here", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(to(remote));
  const std::string id = local.open("kind=ssh&host=box&path=~/work");
  REQUIRE(local.reaches(id, "ready"));
  const std::string prefix = std::format("/api/v1/trees/{}/", id);

  const auto node = local.get(prefix + "node", {{"id", "4"}});
  REQUIRE(node);
  CHECK(node->status == 200);
  CHECK(node->body == R"({"id":4,"name":"from-host"})");
  CHECK_THAT(node->get_header_value("Content-Type"), StartsWith("application/json"));
  const FakeRemote::Seen last = remote.seen().back();
  CHECK(last.method == "GET");
  CHECK(last.target == "/api/v1/node?id=4");
  CHECK(last.host == std::format("127.0.0.1:{}", remote.port));
  CHECK(last.token == kRemoteToken);

  // The query is made again from the decoded parameters.
  REQUIRE(local.get(prefix + "resolve", {{"path", "/a b&c"}}));
  CHECK(remote.seen().back().target == "/api/v1/resolve?path=%2Fa%20b%26c");

  const auto status = local.get(prefix + "status");
  REQUIRE(status);
  const JsonValue body = test::json(*status);
  const auto local_status = local.get("/api/v1/status");
  REQUIRE(local_status);
  CHECK(*body.find("root_path")->string() == "/home/remote");
  CHECK(*body.find("state")->string() == "ready");
  CHECK(*body.find("build")->string() == *test::json(*local_status).find("build")->string());
  const JsonValue& info = *body.find("remote");
  CHECK(*info.find("host")->string() == "box");
  CHECK(*info.find("path")->string() == "~/work");
  CHECK(*info.find("state")->string() == "ready");
  CHECK(info.find("problem")->is_null());
  CHECK(*info.find("local_version")->string() == ssh::version_text());

  // Status, Retry-After and an empty answer are passed on; other headers are not.
  const auto busy = local.post(prefix + "rescan");
  REQUIRE(busy);
  CHECK(busy->status == 409);
  CHECK(busy->get_header_value("Retry-After") == "3");
  CHECK_FALSE(busy->has_header("X-Other"));
  CHECK(remote.seen().back().method == "POST");
  const auto mount = local.post(prefix + "scan/mount?id=7&scan=2&map_instance=host-map");
  REQUIRE(mount);
  CHECK(mount->status == 202);
  CHECK(remote.seen().back().method == "POST");
  CHECK(remote.seen().back().target.contains("map_instance=host-map"));
  CHECK(remote.seen().back().target.contains("id=7"));
  CHECK(remote.seen().back().target.contains("scan=2"));
  const auto cleared = local.post(prefix + "set/clear?revision=7");
  REQUIRE(cleared);
  CHECK(cleared->status == 204);
  // The largest review selection fits in the same forwarding limit as other tree calls.
  const auto mask = "10000-" + std::string(2500, 'f');
  REQUIRE(local.post(prefix + "set/remove?revision=7&selection=" + mask));
  CHECK(remote.seen().back().target.contains("selection=" + mask));

  // Answered here, or not at all.
  const std::size_t before = remote.seen().size();
  const auto groups = local.get(prefix + "groups");
  REQUIRE(groups);
  CHECK(groups->status == 200);
  CHECK(test::error_code(*local.post(prefix + "reveal?id=1")) == "not_supported");
  CHECK(local.get(prefix + "nothing")->status == 404);
  CHECK(local.get(prefix + "../../etc")->status == 404);
  CHECK(local.get(prefix + "sources")->status == 404);
  CHECK(local.post(prefix + "set/mark-drive-folder?id=1&scan=2&revision=3")->status == 404);
  CHECK(local.post(prefix + "node?id=1")->status == 405);
  CHECK(test::error_code(*local.get(prefix + "node", {{"Id", "1"}})) == "bad_parameter");
  CHECK(test::error_code(*local.get("/api/v1/trees/h-0000000000/status")) == "no_tree");
  CHECK(local.get("/api/v1/trees/box/status")->status == 404);
  CHECK(remote.seen().size() == before);

  const auto no_token = local.client->Get(prefix + "status");
  REQUIRE(no_token);
  CHECK(no_token->status == local.client->Get("/api/v1/status")->status);
  CHECK(no_token->status == 403);
  CHECK(remote.seen().size() == before);

  REQUIRE(local.get("/api/v1/sources"));
  CHECK_FALSE(local.answers.contains(kRemoteToken));
  CHECK_THAT(local.log.text(), ContainsSubstring("box: maior: serving"));
  CHECK_FALSE(local.log.text().contains(kRemoteToken));
  CHECK_THAT(local.log.text(), ContainsSubstring("box: maior: before the URL"));
}

TEST_CASE("an answer of the host that is not JSON becomes 502 remote_bad_answer", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(to(remote));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  remote.html = true;
  const auto node = local.get(std::format("/api/v1/trees/{}/node?id=1", id));
  REQUIRE(node);
  CHECK(node->status == 502);
  CHECK(test::error_code(*node) == "remote_bad_answer");
}

TEST_CASE("open twice gives one host; a bad kind or host starts no process", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(to(remote));
  const auto first = local.post("/api/v1/sources/open?kind=ssh&host=box&path=~/work");
  const auto second = local.post("/api/v1/sources/open?kind=ssh&host=box&path=~/work");
  REQUIRE(first);
  REQUIRE(second);
  const JsonValue one = test::json(*first);
  const JsonValue two = test::json(*second);
  CHECK(*one.find("id")->string() == *two.find("id")->string());
  CHECK(*one.find("created")->boolean());
  CHECK_FALSE(*two.find("created")->boolean());
  const auto sources = local.get("/api/v1/sources");
  REQUIRE(sources);
  const JsonValue list = test::json(*sources);
  const auto& items = *list.find("sources")->array();
  REQUIRE(items.size() == 2);
  CHECK(*items[0].find("id")->string() == "local");
  CHECK(*items[0].find("kind")->string() == "local");
  CHECK(*items[0].find("root_path")->string() == "/r");
  CHECK(*items[1].find("id")->string() == *one.find("id")->string());
  CHECK(*items[1].find("kind")->string() == "ssh");
  CHECK(*items[1].find("host")->string() == "box");
  CHECK(*items[1].find("root_path")->string() == "~/work");
  CHECK(items[1].find("state")->string() != nullptr);

  // The first ssh has started before the fake records elsewhere.
  REQUIRE(local.reaches(*one.find("id")->string(), "ready"));
  const Host other;
  Local l(to(remote));
  CHECK(test::error_code(*l.post("/api/v1/sources/open?kind=local&path=/tmp")) == "bad_parameter");
  CHECK(test::error_code(*l.post("/api/v1/sources/open?kind=ssh&host=-oProxyCommand=x")) ==
        "bad_host");
  CHECK(test::error_code(*l.post("/api/v1/sources/open?kind=ssh&host=a%20b")) == "bad_host");
  CHECK(test::error_code(*l.post("/api/v1/sources/open?kind=ssh&host=box&path=work")) ==
        "bad_parameter");
  CHECK(l.post("/api/v1/sources/open?kind=ssh&host=-oProxyCommand=x")->status == 400);
  CHECK_FALSE(other.started());
}

TEST_CASE("a host end opens no host and says so in its status", "[posix]") {
  const Host host;
  Local local({}, false);
  const auto opened = local.post("/api/v1/sources/open?kind=ssh&host=box");
  REQUIRE(opened);
  CHECK(opened->status == 501);
  CHECK(test::error_code(*opened) == "not_supported");
  CHECK_FALSE(host.started());
  CHECK_FALSE(*test::json(*local.get("/api/v1/status")).find("ssh_sources")->boolean());
  CHECK(local.get("/api/v1/ssh/hosts")->body == R"({"hosts":[]})");
  CHECK(test::json(*local.get("/api/v1/sources")).find("sources")->array()->size() == 1);
}

TEST_CASE("the status of a local server says that it opens hosts", "[posix]") {
  Local local;
  CHECK(*test::json(*local.get("/api/v1/status")).find("ssh_sources")->boolean());
  const fs::path config = local.home.path() / ".ssh/config";
  test::write_text(config, "Host build-host *.lan !x\nHost box\n");
  // Whatever the umask: a config that others may change gives no host.
  test::set_file_mode(config, 0644);
  CHECK(local.get("/api/v1/ssh/hosts")->body ==
        R"({"hosts":[{"name":"build-host","from":"config"},{"name":"box","from":"config"}]})");
}

TEST_CASE("a missing Linux helper is installed before retrying the original connection",
          "[posix]") {
  const Host host;
  FakeRemote remote;
  auto options = to(remote);
  std::atomic<int> installs = 0;
  options.install = [&](const auto&, const auto& name,
                        std::stop_token) -> std::expected<void, std::string> {
    ++installs;
    if (name != "box") return std::unexpected("wrong host");
    host.install_fake();
    return {};
  };
  Local local(std::move(options));
  const std::string id = local.open("kind=ssh&host=box&path=/example");
  REQUIRE(local.reaches(id, "ready"));
  CHECK(installs == 1);
}

TEST_CASE("a failed SSH monitor launch refuses open and reconnect without stranding a host",
          "[posix][startup]") {
  const Host host;
  SshSourceOptions ssh;
  std::atomic<int> starts = 0;
  ssh.launch_monitor = [&](WorkerTask work) {
    const auto n = ++starts;
    if (n == 1) return std::jthread{};
    if (n == 3)
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    return std::jthread(std::move(work));
  };
  Local local(std::move(ssh));
  const auto refused = local.post("/api/v1/sources/open?kind=ssh&host=box");
  REQUIRE(refused);
  CHECK(refused->status == 500);
  CHECK(test::error_code(*refused) == "open_failed");
  CHECK_FALSE(host.started());
  const auto id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "failed"));
  const auto reconnect = std::format("/api/v1/trees/{}/reconnect", id);
  const auto failed = local.post(reconnect);
  REQUIRE(failed);
  CHECK(failed->status == 500);
  CHECK(test::error_code(*failed) == "open_failed");
  CHECK(local.state(id) == "failed");
  REQUIRE(local.post(reconnect)->status == 202);
  REQUIRE(local.reaches(id, "failed"));
  CHECK(starts == 4);
}

TEST_CASE("an SSH setup exception ends that connection and leaves the server usable", "[posix]") {
  const Host host;
  std::atomic<int> calls = 0;
  SshSourceOptions ssh;
  ssh.install = [&](const auto&, const auto&, std::stop_token) -> std::expected<void, std::string> {
    ++calls;
    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again),
                            "private detail");
  };
  Local local(std::move(ssh));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "failed"));
  CHECK(calls == 1);
  CHECK_FALSE(local.remote(id).find("message")->string()->contains("private detail"));
  CHECK(local.get("/api/v1/status")->status == 200);
}

TEST_CASE("the problems of a host before its server runs", "[posix]") {
  SECTION("no maior on the host") {
    const Host host;
    Local local;
    const std::string id = local.open("kind=ssh&host=box");
    REQUIRE(local.reaches(id, "failed"));
    const JsonValue remote = local.remote(id);
    CHECK(*remote.find("problem")->string() == "missing");
    CHECK(remote.find("command")->is_null());
    CHECK_THAT(*remote.find("message")->string(),
               ContainsSubstring(std::string(ssh::version_text())));
    CHECK_THAT(*remote.find("message")->string(), ContainsSubstring("box"));
  }
  SECTION("another version") {
    const Host host;
    host.install_fake("maior 0.0.1");
    Local local;
    const std::string id = local.open("kind=ssh&host=box");
    REQUIRE(local.reaches(id, "failed"));
    const JsonValue remote = local.remote(id);
    CHECK(*remote.find("problem")->string() == "version");
    CHECK(remote.find("command")->is_null());
    CHECK_THAT(*remote.find("message")->string(),
               ContainsSubstring(std::string(ssh::version_text())));
  }
  SECTION("no key") {
    const Host host("denied");
    Local local;
    const std::string id = local.open("kind=ssh&host=box");
    REQUIRE(local.reaches(id, "failed"));
    const JsonValue remote = local.remote(id);
    CHECK(*remote.find("problem")->string() == "auth");
    CHECK_THAT(*remote.find("message")->string(), ContainsSubstring("key or an agent"));
  }
  SECTION("unknown host key") {
    const Host host("hostkey");
    Local local;
    const std::string id = local.open("kind=ssh&host=box");
    REQUIRE(local.reaches(id, "failed"));
    const JsonValue remote = local.remote(id);
    CHECK(*remote.find("problem")->string() == "host_key");
    CHECK(*remote.find("message")->string() ==
          "The key of box is not known. Connect once in a terminal: ssh box");
    CHECK(*remote.find("command")->string() == "ssh box");
  }
  SECTION("another failure gives the last line of ssh") {
    const Host host("refused");
    Local local;
    const std::string id = local.open("kind=ssh&host=box");
    REQUIRE(local.reaches(id, "failed"));
    const JsonValue remote = local.remote(id);
    CHECK(*remote.find("problem")->string() == "unreachable");
    CHECK(*remote.find("message")->string() ==
          "ssh: connect to host box port 22: Connection refused");
    CHECK(remote.find("command")->is_null());
  }
  SECTION("no answer") {
    const Host host("silent");
    Local local(SshSourceOptions{.times = {.url = std::chrono::milliseconds(500)}});
    const std::string id = local.open("kind=ssh&host=box");
    REQUIRE(local.reaches(id, "failed"));
    CHECK(*local.remote(id).find("problem")->string() == "timeout");
    CHECK_FALSE(os::process_alive(host.pid()));
  }
}

TEST_CASE("close ends ssh and forgets the tree", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(to(remote));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const int pid = host.pid();
  const fs::path socket = host.socket();
  REQUIRE(fs::exists(socket));
  const auto start = std::chrono::steady_clock::now();
  const auto closed = local.post(std::format("/api/v1/sources/close?source={}", id));
  REQUIRE(closed);
  CHECK(closed->status == 204);
  CHECK(test::wait_until([&] { return !os::process_alive(pid); }, std::chrono::seconds(6)));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(6));
  CHECK_FALSE(fs::exists(socket));
  CHECK(test::error_code(*local.get(std::format("/api/v1/trees/{}/status", id))) == "no_tree");
  CHECK(test::error_code(*local.post(std::format("/api/v1/sources/close?source={}", id))) ==
        "no_tree");
}

TEST_CASE("a closing host cannot remove its replacement's socket", "[posix]") {
  using namespace std::chrono_literals;
  const Host host;
  host.install_fake();
  FakeRemote remote;
  auto options = to(remote);
  std::binary_semaphore stopped(0), finish(0);
  bool first = true;
  options.launch_monitor = [&](WorkerTask work) {
    if (!std::exchange(first, false)) return std::jthread(std::move(work));
    return std::jthread([&, work = std::move(work)](std::stop_token stop) mutable {
      work(stop);
      // The registry has dropped the first tunnel. Hold its final join until B is usable.
      stopped.release();
      (void)finish.try_acquire_for(10s);
    });
  };
  Local local(std::move(options));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const auto original = host.socket();
  int closed = 0;
  std::jthread closing([&] {
    httplib::Client client("127.0.0.1", local.server->port());
    const auto result =
        client.Post("/api/v1/sources/close?source=" + id, local.auth, "", "text/plain");
    if (result) closed = result->status;
  });
  REQUIRE(stopped.try_acquire_for(10s));
  REQUIRE(local.open("kind=ssh&host=box") == id);
  REQUIRE(local.reaches(id, "ready"));
  const auto replacement = host.socket();
  CHECK(replacement != original);
  REQUIRE(fs::is_socket(replacement));
  finish.release();
  closing.join();
  CHECK(closed == 204);
  CHECK_FALSE(fs::exists(original));
  CHECK(fs::is_socket(replacement));
  const auto node = local.get("/api/v1/trees/" + id + "/node", {{"id", "4"}});
  REQUIRE(node);
  CHECK(node->status == 200);
}

using std::chrono::milliseconds;

SshSourceOptions retry_after(const FakeRemote& remote, milliseconds first, milliseconds next) {
  SshSourceOptions options = to(remote);
  options.times.retry = {first, next, next};
  return options;
}

TEST_CASE("reconnecting a host never replays a set delete", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(retry_after(remote, milliseconds(600), milliseconds(50)));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const std::string path =
      std::format("/api/v1/trees/{}/set/delete?scan=7&revision=42&attempt=321", id);
  const auto posted = local.post(path);
  REQUIRE(posted);
  CHECK(posted->status == 409);
  CHECK(test::error_code(*posted) == "stale_revision");
  REQUIRE(::kill(host.pid(), SIGKILL) == 0);
  REQUIRE(local.reaches(id, "connecting"));
  const auto offline = local.post(path);
  REQUIRE(offline);
  CHECK(test::error_code(*offline) == "remote_down");
  REQUIRE(local.reaches(id, "ready"));
  std::size_t count = 0;
  for (const auto& seen : remote.seen()) {
    if (seen.method != "POST" || !seen.target.starts_with("/api/v1/set/delete?")) continue;
    ++count;
    CHECK(seen.target.contains("scan=7"));
    CHECK(seen.target.contains("revision=42"));
    CHECK(seen.target.contains("attempt=321"));
  }
  CHECK(count == 1);
}

TEST_CASE("a dropped host connects again by itself, also after later drops", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(retry_after(remote, milliseconds(600), milliseconds(50)));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const auto busy = local.post(std::format("/api/v1/trees/{}/reconnect", id));
  REQUIRE(busy);
  CHECK(busy->status == 409);
  CHECK(test::error_code(*busy) == "connected");

  // More drops than tries: each try that gets to ready starts the count again.
  for (int drop = 0; drop < 4; ++drop) {
    const int pid = host.pid();
    REQUIRE(::kill(pid, SIGKILL) == 0);
    REQUIRE(local.reaches(id, "connecting"));
    CHECK(local.remote(id).find("problem")->is_null());
    CHECK(test::error_code(*local.get(std::format("/api/v1/trees/{}/node?id=1", id))) ==
          "remote_down");
    REQUIRE(local.reaches(id, "ready"));
    CHECK(host.pid() != pid);
  }
  CHECK(host.starts() == 5);
  CHECK_THAT(local.log.text(), ContainsSubstring("box: the connection ended; trying again"));
}

TEST_CASE("after three failed tries a dropped host is failed", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(retry_after(remote, milliseconds(50), milliseconds(50)));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  SECTION("a failure without a fix of its own is a drop") {
    host.set_mode("refused");
    REQUIRE(::kill(host.pid(), SIGKILL) == 0);
    REQUIRE(local.reaches(id, "failed"));
    const JsonValue info = local.remote(id);
    CHECK(*info.find("problem")->string() == "dropped");
    CHECK(*info.find("message")->string() == "The connection to box ended.");
  }
  SECTION("a named problem of the last try is shown") {
    fs::remove(host.binary());
    REQUIRE(::kill(host.pid(), SIGKILL) == 0);
    REQUIRE(local.reaches(id, "failed"));
    CHECK(*local.remote(id).find("problem")->string() == "missing");
  }
  CHECK(host.starts() == 4);
  std::this_thread::sleep_for(milliseconds(300));
  CHECK(host.starts() == 4);

  // A reconnect after that is a first connect again.
  host.set_mode("run");
  host.install_fake();
  const auto again = local.post(std::format("/api/v1/trees/{}/reconnect", id));
  REQUIRE(again);
  CHECK(again->status == 202);
  CHECK(local.remote(id).find("problem")->is_null());
  CHECK(local.reaches(id, "ready"));
}

TEST_CASE("a failed first connect is not tried again", "[posix]") {
  const Host host("refused");
  FakeRemote remote;
  Local local(retry_after(remote, milliseconds(20), milliseconds(20)));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "failed"));
  std::this_thread::sleep_for(milliseconds(300));
  CHECK(host.starts() == 1);
  CHECK(*local.remote(id).find("problem")->string() == "unreachable");
}

TEST_CASE("close and stop end a wait to try again at once", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(retry_after(remote, std::chrono::seconds(30), std::chrono::seconds(30)));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  REQUIRE(::kill(host.pid(), SIGKILL) == 0);
  REQUIRE(local.reaches(id, "connecting"));
  REQUIRE(test::wait_until([&] { return local.log.text().contains("trying again"); }));
  const auto start = std::chrono::steady_clock::now();
  SECTION("close") {
    const auto closed = local.post(std::format("/api/v1/sources/close?source={}", id));
    REQUIRE(closed);
    CHECK(closed->status == 204);
  }
  SECTION("stop of the server") { local.server.reset(); }
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
  CHECK(host.starts() == 1);
}

TEST_CASE("reconnect in a wait to try again tries at once; during a try it is refused", "[posix]") {
  const Host host;
  host.install_fake();
  FakeRemote remote;
  Local local(retry_after(remote, std::chrono::seconds(30), std::chrono::seconds(30)));
  const std::string id = local.open("kind=ssh&host=box");
  const std::string reconnect = std::format("/api/v1/trees/{}/reconnect", id);
  REQUIRE(local.reaches(id, "ready"));
  REQUIRE(::kill(host.pid(), SIGKILL) == 0);
  // Until the old ssh is gone the answer is 409; then the wait has begun.
  const auto start = std::chrono::steady_clock::now();
  REQUIRE(test::wait_until([&] { return local.post(reconnect)->status == 202; }));
  REQUIRE(local.reaches(id, "ready"));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
  CHECK(host.starts() == 2);

  host.set_mode("silent");
  REQUIRE(::kill(host.pid(), SIGKILL) == 0);
  REQUIRE(test::wait_until([&] { return local.post(reconnect)->status == 202; }));
  REQUIRE(test::wait_until([&] { return host.starts() == 3; }));
  const auto refused = local.post(reconnect);
  REQUIRE(refused);
  CHECK(refused->status == 409);
  CHECK(test::error_code(*refused) == "connected");
  CHECK(local.state(id) == "connecting");
  const int pid = host.pid();
  REQUIRE(local.post(std::format("/api/v1/sources/close?source={}", id)));
  CHECK_FALSE(os::process_alive(pid));
}

TEST_CASE("close kills an ssh that ignores SIGTERM", "[posix]") {
  const Host host("stubborn");
  host.install_fake();
  FakeRemote remote;
  SshSourceOptions options = to(remote);
  options.times.stop = milliseconds(300);
  options.times.kill = milliseconds(300);
  Local local(std::move(options));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const int pid = host.pid();
  const auto start = std::chrono::steady_clock::now();
  SECTION("close") { REQUIRE(local.post(std::format("/api/v1/sources/close?source={}", id))); }
  SECTION("stop of the server") { local.server.reset(); }
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3));
  CHECK_FALSE(os::process_alive(pid));
}

TEST_CASE("close does not wait for a process that ssh left with the output open", "[posix]") {
  const Host host("orphan");
  host.install_fake();
  FakeRemote remote;
  SshSourceOptions options = to(remote);
  options.times.stop = milliseconds(300);
  options.times.kill = milliseconds(300);
  Local local(std::move(options));
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const int pid = host.pid();
  const int orphan = std::stoi(test::read_text(host.record.path() / "orphan"));
  const auto start = std::chrono::steady_clock::now();
  SECTION("close") { REQUIRE(local.post(std::format("/api/v1/sources/close?source={}", id))); }
  SECTION("stop of the server") { local.server.reset(); }
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3));
  CHECK_FALSE(os::process_alive(pid));
  CHECK(os::process_alive(orphan));
  ::kill(orphan, SIGKILL);
}

TEST_CASE("at most 4 hosts are open", "[posix]") {
  const Host host("silent");
  Local local;
  for (int i = 0; i < 4; ++i) (void)local.open(std::format("kind=ssh&host=box&path=/p{}", i));
  const auto fifth = local.post("/api/v1/sources/open?kind=ssh&host=box&path=/p4");
  REQUIRE(fifth);
  CHECK(fifth->status == 409);
  CHECK(test::error_code(*fifth) == "too_many");
}

TEST_CASE("without delete a question of the host gets no answer", "[posix]") {
  const Host host;
  host.install_fake(ssh::version_text(),
                    "echo 'maior-confirm 0123456789abcdef {\"kind\":\"item\",\"path\":\"/x\","
                    "\"dir\":false,\"allocated\":1,\"files\":1}'");
  FakeRemote remote;
  auto confirmation = std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  Local local(SshSourceOptions{.confirmation = confirmation,
                               .remote_port = [port = remote.port] { return port; }});
  const std::string id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  CHECK(test::read_text(host.record.path() / "args").find("--allow-delete") == std::string::npos);
  REQUIRE(local.post(std::format("/api/v1/sources/close?source={}", id)));
  CHECK(test::wait_until([&] { return fs::exists(host.binary().parent_path() / "input"); }));
  CHECK(test::read_text(host.binary().parent_path() / "input").empty());
  CHECK(confirmation->asked().empty());
  CHECK_FALSE(local.log.text().contains("maior-confirm"));
}

TEST_CASE("one dialog at a time: a second question waits for the first", "[posix]") {
  auto inner = std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  removal::SerialConfirmation serial(inner);
  inner->hold();
  std::atomic<int> answered = 0;
  std::jthread first([&] {
    (void)serial.ask(removal::Question{.path = "/a"}, {});
    ++answered;
  });
  inner->wait_asked(1);
  std::jthread second([&] {
    (void)serial.ask(removal::Question{.path = "/b"}, {});
    ++answered;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(inner->asked().size() == 1);
  inner->let_go();
  first.join();
  second.join();
  CHECK(answered == 2);
  CHECK(inner->asked().size() == 2);

  std::stop_source stop;
  inner->hold();
  std::jthread held([&] { (void)serial.ask(removal::Question{.path = "/c"}, {}); });
  inner->wait_asked(3);
  CHECK(serial.ask(removal::Question{.path = "/d"}, [&] {
    stop.request_stop();
    return stop.get_token();
  }()) == removal::Answer::keep);
  inner->let_go();
}

// Use a real endpoint behind the test forward. Both sides live in this process so
// the endpoint sees the same synthetic mount metadata as the test. No host login.
TEST_CASE("the SSH map preserves the remote removal decision and its log result", "[posix]") {
  const Host host;
  host.install_fake();
  const test::TempDir tree;
  const auto root = fs::canonical(tree.path());
  const auto item = root / "share/folder/selected";
  const auto survivor = root / "survivor";
  test::write_file(item, 16384);
  fs::create_hard_link(item, survivor);
  // An ordinary file in place of the log directory simulates a failed write.
  const auto blocked = host.home.path() / "not-a-directory";
  test::write_text(blocked, "untouched");
  auto remote_consent = std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  auto remote = MapServer::start({
      .root = root.generic_string(),
      .scan = disk_scanner(2),
      .token = std::string(kRemoteToken),
      .deletion = DeleteOptions{.confirmation = remote_consent,
                                .home = host.home.path().generic_string(),
                                .log_file = blocked / "deletes.log",
                                .remote_confirmation = true},
  });
  REQUIRE(remote);
  auto& service = (*remote)->service();
  service.wait_until_idle();
  REQUIRE(service.ready());
  auto local_consent = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Local local(SshSourceOptions{.allow_delete = true,
                               .confirmation = local_consent,
                               .remote_port = [port = (*remote)->port()] { return port; }});
  const auto id = local.open("kind=ssh&host=box");
  REQUIRE(local.reaches(id, "ready"));
  const auto prefix = std::format("/api/v1/trees/{}/", id);
  const auto read = [&](std::string route, const httplib::Params& params = {}) {
    const auto reply = local.get(prefix + route, params);
    REQUIRE(reply);
    REQUIRE(reply->status == 200);
    return test::json(*reply);
  };
  const auto node = read("resolve", {{"path", item.generic_string()}});
  const auto scan = *node.find("scan_id")->number()->count;
  const auto target = *node.find("id")->number()->count;
  const auto empty = read("set");
  const auto add = local.post(std::format("{}set/add?scan={}&id={}&revision={}", prefix, scan,
                                          target, *empty.find("revision")->number()->count));
  REQUIRE(add);
  REQUIRE(add->status == 200);
  const auto marked = read("set");
  const auto revision = *marked.find("revision")->number()->count;
  const auto one = std::format("{}delete?scan={}&id={}&attempt=37", prefix, scan, target);
  const auto all =
      std::format("{}set/delete?scan={}&revision={}&attempt=37", prefix, scan, revision);
#if defined(__linux__)
  SECTION("a nested mount appearing after Mark blocks both routes before consent") {
    const test::LinuxMount mount(root / "share");
    for (const auto& route : {one, all}) {
      const auto refused = local.post(route);
      REQUIRE(refused);
      REQUIRE(refused->status == 409);
      CHECK(test::error_code(*refused) == "protected");
    }
    CHECK(read("set").find("revision")->number()->count == revision);
    CHECK(remote_consent->asked().empty());
    CHECK(remote_consent->asked_sets().empty());
    CHECK(fs::equivalent(item, survivor));
  }
#endif
  const auto complete = [&](bool list) {
    REQUIRE(marked.find("hard_links"));
    CHECK(*marked.find("hard_links")->boolean());
    const auto accepted = local.post(list ? all : one);
    REQUIRE(accepted);
    REQUIRE(accepted->status == 202);
    service.wait_until_idle();
    const auto result = read(list ? "set/delete" : "delete");
    CHECK(*result.find("state")->string() == "done");
    CHECK(result.find("attempt")->number()->count == 37);
    REQUIRE(result.find("log_error")->string());
    CHECK_FALSE(result.find("log_error")->string()->empty());
    CHECK(remote_consent->asked().size() == (list ? 0u : 1u));
    CHECK(remote_consent->asked_sets().size() == (list ? 1u : 0u));
    CHECK_FALSE(fs::exists(item));
    CHECK(fs::file_size(survivor) == 16384);
    const auto remaining = read("resolve", {{"path", survivor.generic_string()}});
    CHECK(remaining.find("logical")->number()->count == 16384);
  };
  SECTION("a successful single removal reports a log failure") { complete(false); }
  SECTION("a successful list removal reports a log failure") { complete(true); }
  CHECK(local_consent->asked().empty());
  CHECK(local_consent->asked_sets().empty());
  CHECK(test::read_text(blocked) == "untouched");
}

TEST_CASE("a paused remote mark blocks a mixed list before local confirmation", "[posix]") {
  const Host host;
  host.install_real();
  const test::TempDir tree;
  const auto root = fs::canonical(tree.path());
  test::write_text(root / "ordinary", "same");
  test::write_text(root / "photo", "original");
  auto fake = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Local local(SshSourceOptions{.allow_delete = true, .confirmation = fake});
  const auto id = local.open("kind=ssh&host=box&path=" + root.string());
  REQUIRE(local.reaches(id, "ready"));
  const auto prefix = std::format("/api/v1/trees/{}/", id);
  const auto read = [&](std::string route, const httplib::Params& params = {}) {
    const auto response = local.get(prefix + route, params);
    REQUIRE(response);
    REQUIRE(response->status == 200);
    return test::json(*response);
  };
  const auto wait_ready = [&] {
    REQUIRE(test::wait_until([&] { return *read("status").find("state")->string() == "ready"; }));
  };
  wait_ready();
  for (const auto* name : {"ordinary", "photo"}) {
    const auto node = read("resolve", {{"path", (root / name).string()}});
    const auto response = local.post(std::format(
        "{}set/add?scan={}&id={}&revision={}", prefix, *node.find("scan_id")->number()->count,
        *node.find("id")->number()->count, *read("set").find("revision")->number()->count));
    REQUIRE(response);
    REQUIRE(response->status == 200);
  }
  fs::rename(root / "photo", root / "old");
  test::write_text(root / "photo/new", "other data");
  const auto rescan = local.post(prefix + "rescan");
  REQUIRE(rescan);
  REQUIRE(rescan->status == 202);
  wait_ready();
  const auto listed = read("set", {{"check", "1"}});
  REQUIRE(listed.find("present")->number()->count == 1);
  REQUIRE(listed.find("members")->array()->size() == 2);
  CHECK(listed.find("members")->array()->back().find("paused_id"));
  const auto refused = local.post(std::format("{}set/delete?scan={}&revision={}", prefix,
                                              *listed.find("scan_id")->number()->count,
                                              *listed.find("revision")->number()->count));
  REQUIRE(refused);
  CHECK(refused->status == 409);
  CHECK(test::error_code(*refused) == "changed");
  CHECK(fake->asked_sets().empty());
  CHECK(test::read_text(root / "ordinary") == "same");
  CHECK(test::read_text(root / "photo/new") == "other data");
}

TEST_CASE("an SSH set delete checks the review before asking here and keeps exclusions on cancel",
          "[posix]") {
  const Host host;
  host.install_real();
  const test::TempDir tree;
  test::write_text(tree.path() / "cache/a", "a");
  test::write_text(tree.path() / "cache/keep", "b");
  const std::string root = fs::canonical(tree.path()).generic_string();
  auto fake = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Local local(SshSourceOptions{
      .allow_delete = true, .confirmation = std::make_shared<removal::SerialConfirmation>(fake)});
  const std::string id = local.open("kind=ssh&host=build-host&path=" + root);
  REQUIRE(local.reaches(id, "ready"));
  const std::string prefix = std::format("/api/v1/trees/{}/", id);
  REQUIRE(test::wait_until([&] {
    const auto status = local.get(prefix + "status");
    return status && *test::json(*status).find("state")->string() == "ready";
  }));
  const auto initial = local.get(prefix + "set");
  REQUIRE(initial);
  REQUIRE(initial->status == 200);
  const JsonValue body = test::json(*initial);
  const auto scan = *body.find("scan_id")->number()->count;
  const auto edit = [&](std::string action, std::string path, std::uint64_t revision) {
    const auto node = local.get(prefix + "resolve", {{"path", root + path}});
    REQUIRE(node);
    REQUIRE(node->status == 200);
    const auto number = *test::json(*node).find("id")->number()->count;
    const auto response = local.post(
        std::format("{}set/{}?scan={}&id={}&revision={}", prefix, action, scan, number, revision));
    REQUIRE(response);
    REQUIRE(response->status == 200);
    return *test::json(*response).find("revision")->number()->count;
  };
  const auto marked = edit("add", "/cache", *body.find("revision")->number()->count);
  const auto kept = edit("keep", "/cache/keep", marked);
  const auto remove = [&](std::uint64_t revision) {
    return local.post(std::format("{}set/delete?scan={}&revision={}&attempt={}", prefix, scan,
                                  revision, revision + 1));
  };
  const auto stale = remove(marked);
  REQUIRE(stale);
  CHECK(stale->status == 409);
  CHECK(test::error_code(*stale) == "stale_revision");
  CHECK(fake->asked_sets().empty());
  const auto accepted = remove(kept);
  REQUIRE(accepted);
  REQUIRE(accepted->status == 202);
  REQUIRE(test::wait_until([&] {
    const auto progress = local.get(prefix + "set/delete");
    return progress && *test::json(*progress).find("state")->string() == "cancelled";
  }));
  const auto ended = local.get(prefix + "set/delete");
  REQUIRE(ended);
  const auto result = test::json(*ended);
  REQUIRE(result.find("attempt"));
  CHECK(result.find("attempt")->number()->count == kept + 1);
  const auto asked = fake->asked_sets();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].host == "build-host");
  CHECK(asked[0].kept == 1);
  CHECK(fs::exists(tree.path() / "cache/a"));
  CHECK(fs::exists(tree.path() / "cache/keep"));
  const auto current = local.get(prefix + "set");
  REQUIRE(current);
  CHECK(*test::json(*current).find("revision")->number()->count == kept);
}

TEST_CASE("a delete on a host asks here with the host name and removes the folder there",
          "[posix]") {
  const Host host;
  host.install_real();
  const test::TempDir tree;
  for (const char* name : {"a", "b", "c"}) test::write_text(tree.path() / "cache" / name, "x");
  test::write_text(tree.path() / "keep.txt", "y");
  const std::string root = fs::canonical(tree.path()).generic_string();
  auto fake = std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  Local local(SshSourceOptions{
      .allow_delete = true, .confirmation = std::make_shared<removal::SerialConfirmation>(fake)});
  const std::string id = local.open("kind=ssh&host=build-host&path=" + root);
  REQUIRE(local.reaches(id, "ready"));
  CHECK(host.args().back().contains("--allow-delete --confirm-remote"));
  const std::string prefix = std::format("/api/v1/trees/{}/", id);
  REQUIRE(test::wait_until([&] {
    const auto status = local.get(prefix + "status");
    return status && *test::json(*status).find("state")->string() == "ready";
  }));
  const auto node = local.get(prefix + "resolve", {{"path", root + "/cache"}});
  REQUIRE(node);
  INFO(node->body);
  REQUIRE(node->status == 200);
  const JsonValue body = test::json(*node);
  const auto posted =
      local.post(std::format("{}delete?id={}&scan={}", prefix, *body.find("id")->number()->count,
                             *body.find("scan_id")->number()->count));
  REQUIRE(posted);
  INFO(posted->body);
  REQUIRE(posted->status == 202);
  CHECK(test::wait_until([&] {
    const auto progress = local.get(prefix + "delete");
    return progress && *test::json(*progress).find("state")->string() == "done";
  }));
  CHECK_FALSE(fs::exists(tree.path() / "cache"));
  CHECK(fs::exists(tree.path() / "keep.txt"));
  const auto asked = fake->asked();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].host == "build-host");
  CHECK(asked[0].path == root + "/cache");
  CHECK(asked[0].files == 3);
  CHECK_FALSE(local.log.text().contains("maior-confirm"));
}

}  // namespace
}  // namespace maior::server
