#include <httplib.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <string>
#include <vector>

#include "scan/os.h"
#include "ssh/bundle.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/ports.h"
#include "support/system.h"
#include "support/temp_dir.h"
#include "support/wait.h"
#include "util/json_value.h"

namespace maior {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

std::string first_line(const Fd& output) {
  std::string text;
  std::array<char, 256> buffer{};
  while (!text.contains('\n')) {
    const auto count = os::read_some(output, buffer);
    if (!count || *count == 0) break;
    text.append(buffer.data(), *count);
  }
  return text.substr(0, text.find('\n'));
}

// Stops a server that a failed check left running. The test sets pid to 0 once it waited for
// the server itself: the number may belong to another process by then.
struct StopAtEnd {
  int pid = 0;
  ~StopAtEnd() {
    if (pid > 0) {
      (void)os::terminate(pid);
      (void)os::wait_child(pid);
    }
  }
};

TEST_CASE("serve prints the URL, serves the tree and stops on SIGTERM") {
  const test::TempDir t;
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::write_file(t.path() / "big/huge.bin", 300'000);
  test::write_text(t.path() / "top.txt", "hello");
  const std::vector<std::string> argv{MAIOR_BINARY, "serve", t.path().string(), "--no-open"};
  auto child = os::spawn(argv, os::Output::capture, os::Output::discard);
  REQUIRE(child);
  StopAtEnd stop{child->pid};

  const std::string url = first_line(child->output);
  REQUIRE_THAT(url, StartsWith("http://127.0.0.1:"));
  const int port = std::stoi(url.substr(url.find(':', 5) + 1));
  const std::string token = url.substr(url.find("token=") + 6);
  httplib::Client client("127.0.0.1", port);
  const httplib::Headers auth{{"X-Maior-Token", token}};

  REQUIRE(test::wait_until([&] {
    const auto status = client.Get("/api/v1/status", auth);
    REQUIRE(status);
    REQUIRE(status->status == 200);
    return *test::json(*status).find("state")->string() == "ready";
  }));
  const auto root = client.Get("/api/v1/node?id=0", auth);
  REQUIRE(root);
  const auto json = parse_json(root->body);
  REQUIRE(json);
  CHECK(json->find("files")->number()->count == 2);
  CHECK(json->find("dirs")->number()->count == 1);
  CHECK(*json->find("path")->string() == fs::canonical(t.path()).generic_string());
  CHECK(client.Get("/api/v1/node?id=0")->status == 403);

  const auto groups = client.Get("/api/v1/rules/groups", auth);
  REQUIRE(groups);
  REQUIRE(groups->status == 200);
  const auto catalog = test::json(*groups);
  REQUIRE_FALSE(catalog.find("groups")->array()->empty());
  CHECK(catalog.find("errors")->array()->empty());
  CHECK(catalog.find("totals") == nullptr);
  const auto retired = client.Post("/api/v1/rules/all-safe?scan=1", auth, "", "text/plain");
  REQUIRE(retired);
  CHECK(retired->status == 404);
  CHECK_FALSE(fs::exists(h.path() / ".local/state/maior/delete-set.json"));

  REQUIRE(os::terminate(child->pid));
  const auto status = os::wait_child(child->pid);
  stop.pid = 0;
  REQUIRE(status);
  CHECK(status->code == 0);

  const fs::path saved = h.path() / ".local/state/maior/scans.json";
  CHECK(test::has_mode(saved, fs::perms::owner_read | fs::perms::owner_write));
  const auto scans = parse_json(test::read_text(saved));
  REQUIRE(scans);
  const JsonValue& first = scans->find("scans")->array()->front();
  CHECK(*first.find("root")->string() == fs::canonical(t.path()).generic_string());
  CHECK(first.find("files")->number()->count == 2);
}

TEST_CASE("Linux serve stops HTTP and reaps a slow xdg-open", "[linux]") {
  MAIOR_ONLY_LINUX();
  const test::TempDir t;
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::write_text(t.path() / "sample", "hello");
  const auto marker = h.path() / "opener";
  test::write_script(h.path() / "xdg-open", R"(trap '' TERM
echo $$ > "$HOME/opener"
exec /bin/sleep 8)");
  // The fake is the only program on PATH. The test never opens a browser.
  const std::vector<std::string> command{"/usr/bin/env", "PATH=" + h.path().string(), "DISPLAY=:90",
                                         "WAYLAND_DISPLAY=", MAIOR_BINARY};
  auto args = command;
  args.insert(args.end(), {"serve", t.path().string()});
  bool focus = false;
  SECTION("the initial launch") {}
  SECTION("a focus request to a server started without a browser") {
    focus = true;
    args.emplace_back("--no-open");
  }
  auto child = os::spawn(args, os::Output::capture, os::Output::discard);
  REQUIRE(child);
  StopAtEnd stop{child->pid};
  const auto url = first_line(child->output);
  REQUIRE_THAT(url, StartsWith("http://127.0.0.1:"));
  const int port = std::stoi(url.substr(url.find(':', 5) + 1));
  httplib::Client client("127.0.0.1", port);
  client.set_connection_timeout(std::chrono::milliseconds(100));
  REQUIRE(client.Get("/"));
  StopAtEnd requester;
  if (focus) {
    CHECK_FALSE(fs::exists(marker));
    args = command;
    args.insert(args.end(), {"open", t.path().string(), "--json"});
    const auto opened = os::spawn(args, os::Output::discard, os::Output::discard);
    REQUIRE(opened);
    requester.pid = opened->pid;
  }
  REQUIRE(test::wait_until([&] { return fs::exists(marker) && !test::read_text(marker).empty(); }));
  const int opener = std::stoi(test::read_text(marker));
  REQUIRE(os::process_alive(opener));
  REQUIRE(os::terminate(child->pid));
  CHECK(os::child_exited(child->pid, std::chrono::seconds(2)));
  CHECK_FALSE(client.Get("/"));
  const auto status = os::wait_child(child->pid);
  stop.pid = 0;
  REQUIRE(status);
  CHECK(status->code == 0);
  CHECK_FALSE(os::process_alive(opener));
  if (requester.pid) {
    CHECK(os::child_exited(requester.pid, std::chrono::seconds(2)));
    (void)os::wait_child(requester.pid);
    requester.pid = 0;
  }
}

// The URL that a serve with these options prints, after which the server is stopped.
std::string serve_once(const std::vector<std::string>& argv) {
  auto child = os::spawn(argv, os::Output::capture, os::Output::discard);
  REQUIRE(child);
  StopAtEnd stop{child->pid};
  const std::string url = first_line(child->output);
  REQUIRE(os::terminate(child->pid));
  const auto status = os::wait_child(child->pid);
  stop.pid = 0;
  REQUIRE(status);
  CHECK(status->code == 0);
  return url;
}

TEST_CASE("serve behind a proxy keeps its port and its token") {
  const test::TempDir t;
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::write_text(t.path() / "tree/top.txt", "hello");
  const fs::path token_file = t.path() / "token";
  const int port = test::fixed_port();
  const std::vector<std::string> argv{MAIOR_BINARY,
                                      "serve",
                                      (t.path() / "tree").string(),
                                      "--no-open",
                                      "--port",
                                      std::to_string(port),
                                      "--public-url",
                                      "http://maior.localhost:1355",
                                      "--token-file",
                                      token_file.string()};
  auto child = os::spawn(argv, os::Output::capture, os::Output::discard);
  REQUIRE(child);
  StopAtEnd stop{child->pid};
  const std::string url = first_line(child->output);
  REQUIRE_THAT(url, StartsWith("http://maior.localhost:1355/#token="));
  const std::string token = url.substr(url.find("token=") + 6);
  CHECK(test::read_text(token_file) == token + "\n");

  httplib::Client client("127.0.0.1", port);
  const httplib::Headers proxied{{"X-Maior-Token", token}, {"Host", "maior.localhost:1355"}};
  const auto status = client.Get("/api/v1/status", proxied);
  REQUIRE(status);
  CHECK(status->status == 200);
  const httplib::Headers wrong{{"X-Maior-Token", token}, {"Host", "other.localhost:1355"}};
  CHECK(client.Get("/api/v1/status", wrong)->status == 403);

  const auto busy = test::run_command(std::format(
      "{} serve {} --no-open --port {}", test::quoted(MAIOR_BINARY), test::quoted(t.path()), port));
  CHECK(busy.exit_code == 1);
  CHECK_THAT(busy.err, ContainsSubstring(std::format("cannot listen on 127.0.0.1:{}", port)));
  CHECK(busy.out.empty());

  REQUIRE(os::terminate(child->pid));
  const auto ended = os::wait_child(child->pid);
  stop.pid = 0;
  REQUIRE(ended);
  CHECK(serve_once(argv) == url);
}

TEST_CASE("serve with a bad token file fails before it listens") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const test::TempDir t;
  const fs::path token_file = t.path() / "token";
  test::write_text(token_file, "short\n");
  fs::permissions(token_file, fs::perms::owner_read | fs::perms::owner_write);
  const auto run = test::run_command(std::format("{} serve {} --no-open --token-file {}",
                                                 test::quoted(MAIOR_BINARY), test::quoted(t.path()),
                                                 test::quoted(token_file)));
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("fewer than 32 characters"));
  CHECK(run.out.empty());
}

TEST_CASE("serve of a missing path fails") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const auto run = test::run_command(
      std::format("{} serve /no/such/dir/for/maior --no-open", test::quoted(MAIOR_BINARY)));
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("cannot serve /no/such/dir/for/maior"));
  CHECK(run.out.empty());
}

TEST_CASE("serve of a file fails") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const test::TempDir t;
  test::write_text(t.path() / "f", "x");
  const auto run = test::run_command(std::format(
      "{} serve {} --no-open", test::quoted(MAIOR_BINARY), test::quoted(t.path() / "f")));
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("ot a directory"));
}

#if defined(_WIN32)
TEST_CASE("Windows serve can mark files locally but refuses remote consent", "[windows]") {
  const test::TempDir t;
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::write_text(t.path() / "files" / "test.txt", "keep");
  const std::vector<std::string> argv{MAIOR_BINARY, "serve",          t.path().string(),
                                      "--no-open",  "--allow-delete", "--no-cache"};
  auto child = os::spawn(argv, os::Output::capture, os::Output::discard);
  REQUIRE(child);
  StopAtEnd stop{child->pid};
  const std::string url = first_line(child->output);
  REQUIRE_THAT(url, StartsWith("http://127.0.0.1:"));
  const int port = std::stoi(url.substr(url.find(':', 5) + 1));
  const httplib::Headers auth{{"X-Maior-Token", url.substr(url.find("token=") + 6)}};
  httplib::Client client("127.0.0.1", port);
  REQUIRE(test::wait_until([&] {
    const auto status = client.Get("/api/v1/status", auth);
    REQUIRE(status);
    REQUIRE(status->status == 200);
    return *test::json(*status).find("state")->string() == "ready";
  }));
  const auto status = client.Get("/api/v1/status", auth);
  REQUIRE(status);
  CHECK(*test::json(*status).find("delete_enabled")->boolean());
  const auto body = test::json(*status);
  CHECK(*body.find("ssh_sources")->boolean() == !ssh::linux_images().empty());
  if (ssh::linux_images().empty()) {
    REQUIRE(body.find("ssh_bundle_missing"));
    CHECK(*body.find("ssh_bundle_missing")->boolean());
  } else {
    CHECK_FALSE(body.find("ssh_bundle_missing"));
  }
  const auto set = client.Get("/api/v1/set", auth);
  REQUIRE(set);
  CHECK(set->status == 200);
  CHECK(client.Get("/api/v1/set")->status == 403);
  REQUIRE(os::terminate(child->pid));
  const auto ended = os::wait_child(child->pid);
  stop.pid = 0;
  REQUIRE(ended);
  CHECK(ended->code == 0);
  const auto remote = test::run_command(
      std::format("{} serve {} --no-open --allow-delete --confirm-remote --exit-on-eof",
                  test::quoted(MAIOR_BINARY), test::quoted(t.path())));
  CHECK(remote.exit_code == 2);
  CHECK(remote.out.empty());
  CHECK_THAT(remote.err, ContainsSubstring("--confirm-remote"));
  const auto stream =
      test::run_command(std::format("{} serve {} --no-open --ssh-stdio --exit-on-eof",
                                    test::quoted(MAIOR_BINARY), test::quoted(t.path())));
  CHECK(stream.exit_code == 2);
  CHECK(stream.out.empty());
  CHECK_THAT(stream.err, ContainsSubstring("unsupported SSH stream endpoint"));
  CHECK(test::read_text(t.path() / "files" / "test.txt") == "keep");
}
#endif

TEST_CASE("on Linux delete and the runner are refused", "[linux]") {
  MAIOR_ONLY_LINUX();
  const test::TempDir h;
  const test::TempHome home(h.path());
  const test::TempDir t;
  const auto serve = test::run_command(std::format(
      "{} serve {} --no-open --allow-delete", test::quoted(MAIOR_BINARY), test::quoted(t.path())));
  CHECK(serve.exit_code == 2);
  CHECK_THAT(serve.err, ContainsSubstring("delete needs a local confirmation dialog"));
  CHECK(serve.out.empty());
  const auto runner = test::run_command(std::format("{} runner probe", test::quoted(MAIOR_BINARY)));
  CHECK(runner.exit_code == 2);
  CHECK_THAT(runner.err, ContainsSubstring("the runner is macOS only"));
}

}  // namespace
}  // namespace maior
