#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "runner/client.h"
#include "runner/paths.h"
#include "runner/protocol.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "support/files.h"
#include "support/system.h"
#include "support/temp_dir.h"
#include "support/wait.h"
#include "util/json_value.h"

namespace maior {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

constexpr std::string_view kScanHead =
    R"({"ok":true,"op":"scan","error":null,"full_disk_access":true,"access":null,)"
    R"("runner_version":"test","runner_commit":"test","scan":)";

// Temp home with a fake installed runner. The launcher script stands in for the runner and
// writes result.json itself.
struct Home {
  Home() : paths(runner::Paths::for_home(dir.path())) {}

  void install() const {
    test::write_text(paths.executable(), "");
    test::write_text(paths.plist(), "");
  }

  [[nodiscard]] fs::path launcher(std::string_view body) const {
    const auto script = dir.path() / "launcher";
    test::write_script(script,
                       std::format("set -e\ncd {}\n{}", test::quoted(paths.state_dir), body));
    return script;
  }

  [[nodiscard]] test::CommandResult maior(const fs::path& launcher, std::string_view args) const {
    return test::run_command(std::format("{}={} {} runner {}", runner::kLauncherVariable,
                                         test::quoted(launcher), test::quoted(MAIOR_BINARY), args),
                             {.home = dir.path()});
  }

  test::TempDir dir;
  runner::Paths paths;
};

std::string answer(std::string_view json) {
  return std::format("printf '%s' '{}' > result.json", json);
}

void make_tree(const fs::path& root) {
  test::write_file(root / "a" / "one.bin", 20'000);
  test::write_file(root / "a" / "b" / "two.bin", 3'000);
  test::write_text(root / "top.txt", "hello");
}

std::string fake_scan_runner(const fs::path& tree) {
  return std::format(
      "cp request.json seen-request.json\n"
      "{{ printf '%s' '{}'; {} scan {} --json; printf '}}'; }} > tmp.json\n"
      "mv tmp.json result.json",
      kScanHead, test::quoted(MAIOR_BINARY), test::quoted(tree));
}

TEST_CASE("a scan through the runner prints its result", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const test::TempDir tree;
  make_tree(tree.path());
  const auto run = home.maior(home.launcher(fake_scan_runner(tree.path())),
                              std::format("scan {} --files 2 --json", test::quoted(tree.path())));
  REQUIRE(run.exit_code == 0);

  const auto seen = parse_json(test::read_text(home.paths.state_file("seen-request.json")));
  REQUIRE(seen);
  CHECK(*seen->find("op")->string() == "scan");
  CHECK(*seen->find("path")->string() == tree.path().string());
  CHECK(seen->find("files")->number()->count == 2);
  CHECK_FALSE(fs::exists(home.paths.state_file(runner::kRequestFile)));

  const auto response = runner::parse_response(run.out);
  REQUIRE(response);
  CHECK(response->full_disk_access == true);
  const auto direct = scan(tree.path(), ScanOptions{});
  REQUIRE(direct);
  CHECK(response->scan->root == direct->root().total);
  CHECK(response->scan->errors.empty());
}

TEST_CASE("a scan through the runner sends --cross as absolute paths", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const test::TempDir tree;
  make_tree(tree.path());
  const auto run = home.maior(
      home.launcher(fake_scan_runner(tree.path())),
      std::format("scan {} --cross a/b/ --cross /elsewhere --json", test::quoted(tree.path())));
  REQUIRE(run.exit_code == 0);
  const auto seen = parse_json(test::read_text(home.paths.state_file("seen-request.json")));
  REQUIRE(seen);
  const auto* cross = seen->find("cross")->array();
  REQUIRE(cross != nullptr);
  REQUIRE(cross->size() == 2);
  CHECK(*(*cross)[0].string() == (tree.path() / "a/b").string());
  CHECK(*(*cross)[1].string() == "/elsewhere");
}

TEST_CASE("the text output of a scan states the access", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const test::TempDir tree;
  make_tree(tree.path());
  const auto run = home.maior(home.launcher(fake_scan_runner(tree.path())),
                              std::format("scan {}", test::quoted(tree.path())));
  REQUIRE(run.exit_code == 0);
  CHECK_THAT(run.out, StartsWith(tree.path().string() + "\n"));
  CHECK_THAT(run.out, ContainsSubstring("files                  3\n"));
  CHECK_THAT(run.out, ContainsSubstring("Full Disk Access of the runner: present"));
}

TEST_CASE("a failed request gives exit code 1 and the message", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const auto run = home.maior(
      home.launcher(answer(
          R"({"ok":false,"op":"scan","error":"cannot scan /nowhere: No such file or directory",)"
          R"("full_disk_access":false,"access":null,"runner_version":"test","runner_commit":"t"})")),
      "scan /nowhere");
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("the scan request failed"));
  CHECK_THAT(run.err, ContainsSubstring("No such file or directory"));
  CHECK_THAT(run.err, ContainsSubstring("Full Disk Access of the runner: NOT present"));
}

TEST_CASE("no answer in time gives exit code 1", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const auto run = home.maior("/usr/bin/true", "probe --timeout 1");
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("did not finish in 1 s"));
  CHECK_FALSE(fs::exists(home.paths.state_file(runner::kRequestFile)));
}

TEST_CASE("a probe prints the access", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const auto run =
      home.maior(home.launcher(answer(
                     R"({"ok":true,"op":"probe","error":null,"full_disk_access":true,"access":)"
                     R"({"protected_dir":"/p","runner_can_list":true,"child_du_can_read":true},)"
                     R"("runner_version":"9.9.9","runner_commit":"abc"})")),
                 "probe");
  REQUIRE(run.exit_code == 0);
  CHECK_THAT(run.out, ContainsSubstring("Full Disk Access of the runner: present"));
  CHECK_THAT(run.out, ContainsSubstring("runner can list /p: yes"));
  CHECK_THAT(run.out, ContainsSubstring("child du can read it: yes"));
  CHECK_THAT(run.out, ContainsSubstring("Runner 9.9.9 (abc)"));
}

TEST_CASE("a benchmark prints the report of the runner", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const auto output = home.paths.state_file(runner::kOutputFile);
  const auto run = home.maior(
      home.launcher(std::format(
          "printf '# report\\n' > output.txt\n{}",
          answer(std::format(R"({{"ok":true,"op":"bench","error":null,"full_disk_access":true,)"
                             R"("access":null,"runner_version":"v","runner_commit":"c",)"
                             R"("bench":{{"report_stem":"s","report_file":"{}"}}}})",
                             output.string())))),
      "bench /tmp --runs 1 --tool du");
  REQUIRE(run.exit_code == 0);
  CHECK_THAT(run.out, StartsWith("# report\n"));
  CHECK_THAT(run.out, ContainsSubstring("Report: " + output.string()));
}

TEST_CASE("a tool path is rejected before anything is sent", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const auto launcher = home.launcher("touch launcher-ran");
  const auto run = home.maior(launcher, "bench /tmp --tool /bin/sh");
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("unknown tool /bin/sh"));
  CHECK_FALSE(fs::exists(home.paths.state_dir));
  CHECK(home.maior(launcher, "bench /tmp --cold").exit_code == 2);
  CHECK(home.maior(launcher, "exec /bin/sh").exit_code == 2);
}

TEST_CASE("help prints the usage and sends nothing", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const auto launcher = home.launcher("touch launcher-ran");
  const auto help = home.maior(launcher, "--help");
  CHECK(help.exit_code == 0);
  CHECK_THAT(help.out, StartsWith("Send one request to the signed runner"));
  CHECK_THAT(help.out, ContainsSubstring("maior runner probe"));
  CHECK(home.maior(launcher, "-h").out == help.out);
  const auto via_help = test::run_command(std::format("{} help runner", test::quoted(MAIOR_BINARY)),
                                          {.home = home.dir.path()});
  CHECK(via_help.exit_code == 0);
  CHECK(via_help.out == help.out);
  CHECK_FALSE(fs::exists(home.paths.state_dir));
  CHECK_FALSE(fs::exists(home.paths.state_dir / "launcher-ran"));
}

TEST_CASE("a missing runner gives the install hint", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  const auto launcher = home.dir.path() / "launcher";
  test::write_script(launcher, "touch \"$HOME/launcher-ran\"");
  const auto run = home.maior(launcher, "probe");
  CHECK(run.exit_code == 1);
  CHECK_THAT(run.err, ContainsSubstring("the runner is not installed"));
  CHECK_THAT(run.err, ContainsSubstring("scripts/install-runner.sh"));
  CHECK_THAT(run.err, ContainsSubstring("docs/runner.md"));
  CHECK_FALSE(fs::exists(home.dir.path() / "launcher-ran"));
  CHECK_FALSE(fs::exists(home.paths.state_dir));
}

// The fake runner answers with a `sleep` in the place of the server.
constexpr std::string_view kFakeServer =
    "cp request.json seen-request.json\n"
    "sleep 60 >/dev/null 2>&1 &\n"
    "echo $! > server.pid\n"
    "printf '{\"ok\":true,\"op\":\"serve\",\"error\":null,\"full_disk_access\":true,"
    "\"access\":null,\"runner_version\":\"t\",\"runner_commit\":\"t\","
    "\"serve\":{\"url\":\"http://127.0.0.1:9/#token=ab\",\"pid\":%s}}' \"$!\" > result.json";

struct ServeClient {
  explicit ServeClient(const Home& home, std::string_view more_args = {}) {
    const std::string command = std::format(
        "HOME={} {}={} exec {} runner serve {} --no-open {}", test::quoted(home.dir.path()),
        runner::kLauncherVariable, test::quoted(home.launcher(kFakeServer)),
        test::quoted(MAIOR_BINARY), test::quoted(home.dir.path()), more_args);
    auto spawned = os::spawn(std::vector<std::string>{"/bin/sh", "-c", command},
                             os::Output::capture, os::Output::discard);
    REQUIRE(spawned);
    child = std::move(*spawned);
    std::array<char, 256> buffer{};
    while (!first_line.contains('\n')) {
      const auto count = os::read_some(child.output, buffer);
      REQUIRE(count);
      if (*count == 0) break;
      first_line.append(buffer.data(), *count);
    }
    first_line = first_line.substr(0, first_line.find('\n'));
    server_pid = std::stoi(test::read_text(home.paths.state_file("server.pid")));
  }

  os::Child child;
  std::string first_line;
  int server_pid = 0;
};

bool gone(int pid) {
  return test::wait_until([pid] { return !os::process_alive(pid); });
}

TEST_CASE("serve through the runner prints the URL and stops the server on SIGTERM", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  ServeClient client(home);
  CHECK(client.first_line == "http://127.0.0.1:9/#token=ab");
  CHECK_FALSE(fs::exists(home.paths.state_file(runner::kResultFile)));
  const auto seen = parse_json(test::read_text(home.paths.state_file("seen-request.json")));
  REQUIRE(seen);
  CHECK(*seen->find("op")->string() == "serve");
  CHECK(seen->find("client_pid")->number()->count == static_cast<std::uint64_t>(client.child.pid));
  CHECK(os::process_alive(client.server_pid));

  REQUIRE(os::terminate(client.child.pid));
  const auto status = os::wait_child(client.child.pid);
  REQUIRE(status);
  CHECK(status->code == 0);
  CHECK(gone(client.server_pid));
}

TEST_CASE("serve through the runner sends the port, the public URL and the token", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const fs::path token_file = home.dir.path() / "token";
  {
    ServeClient client(home, std::format("--port 41000 --public-url HTTP://Maior.localhost:1355 "
                                         "--token-file {}",
                                         test::quoted(token_file)));
    REQUIRE(os::terminate(client.child.pid));
    (void)os::wait_child(client.child.pid);
    CHECK(gone(client.server_pid));
  }
  const auto seen = parse_json(test::read_text(home.paths.state_file("seen-request.json")));
  REQUIRE(seen);
  CHECK(seen->find("port")->number()->count == 41000);
  CHECK(*seen->find("public_url")->string() == "http://maior.localhost:1355");
  CHECK(seen->find("token_file") == nullptr);
  const std::string token = *seen->find("token")->string();
  CHECK(token.size() == 64);
  CHECK(test::read_text(token_file) == token + "\n");
  CHECK(fs::status(token_file).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
  CHECK(seen->find("allow_delete") == nullptr);
}

TEST_CASE("serve through the runner sends allow_delete", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  {
    ServeClient client(home, "--allow-delete --no-cache");
    REQUIRE(os::terminate(client.child.pid));
    (void)os::wait_child(client.child.pid);
    CHECK(gone(client.server_pid));
  }
  const auto seen = parse_json(test::read_text(home.paths.state_file("seen-request.json")));
  REQUIRE(seen);
  CHECK(*seen->find("allow_delete")->boolean());
  REQUIRE(seen->find("no_cache"));
  CHECK(*seen->find("no_cache")->boolean());
}

TEST_CASE("serve through the runner checks its options before it sends anything", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  const fs::path token_file = home.dir.path() / "token";
  test::write_text(token_file, "short");
  fs::permissions(token_file, fs::perms::owner_read | fs::perms::owner_write);
  const auto bad_token = home.maior(
      home.launcher(kFakeServer), std::format("serve . --token-file {}", test::quoted(token_file)));
  CHECK(bad_token.exit_code == 1);
  CHECK_THAT(bad_token.err, ContainsSubstring("fewer than 32 characters"));
  CHECK_FALSE(fs::exists(home.paths.state_file("seen-request.json")));

  const auto bad_port = home.maior(home.launcher(kFakeServer), "serve . --port 0");
  CHECK(bad_port.exit_code == 2);
  CHECK_THAT(bad_port.err, ContainsSubstring("'--port' needs a number from 1 to 65535"));
  const auto bad_url = home.maior(home.launcher(kFakeServer), "serve . --public-url x");
  CHECK(bad_url.exit_code == 2);
  CHECK_THAT(bad_url.err, ContainsSubstring("'--public-url' needs a URL"));
}

TEST_CASE("serve through the runner ends when the server ends", "[macos]") {
  MAIOR_ONLY_MACOS();
  const Home home;
  home.install();
  ServeClient client(home);
  REQUIRE(os::terminate(client.server_pid));
  const auto status = os::wait_child(client.child.pid);
  REQUIRE(status);
  CHECK(status->code == 1);
}

}  // namespace
}  // namespace maior
