#include <httplib.h>
#include <signal.h>
#include <stdlib.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include "cli/ssh.h"
#include "scan/os.h"
#include "ssh/bundle.h"
#include "support/files.h"
#include "support/ports.h"
#include "support/system.h"
#include "support/temp_dir.h"
#include "support/wait.h"

namespace maior::cli {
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

TEST_CASE("a shell word keeps its text, and ~/ stays outside the quotes") {
  CHECK(shell_word("/srv/a b") == "'/srv/a b'");
  CHECK(shell_word("it's") == "'it'\\''s'");
  CHECK(shell_word("$(rm -rf ~)") == "'$(rm -rf ~)'");
  CHECK(shell_word("~") == "~");
  CHECK(shell_word("~/") == "~/");
  CHECK(shell_word("~/data dir") == "~/'data dir'");
  CHECK(shell_word("~other") == "'~other'");
}

// fish takes \\ and \' inside single quotes as escapes, so a backslash stays outside them.
TEST_CASE("a shell word keeps a backslash outside the quotes") {
  CHECK(shell_word("a\\b") == "'a'\\\\'b'");
  CHECK(shell_word("\\';touch x;#") == "''\\\\''\\'';touch x;#'");
  for (const std::string word : {"a\\b", "e\\", "\\';touch x;#", "it's $(id) `id` \"q\""}) {
    for (const char* shell : {"/bin/sh", "/bin/bash", "/bin/zsh"}) {
      if (!fs::exists(shell)) continue;
      const auto result = test::run_command(
          std::format("{} -c {}", shell, test::quoted("printf %s " + shell_word(word))));
      CHECK(result.out == word);
    }
  }
}

TEST_CASE("the remote command checks the binary and starts serve on the remote port") {
  SshArgs args{.host = "box", .path = "/srv/x", .threads = 3, .token_file = "~/t"};
  const std::string command = ssh_remote_command(args, 23456, "http://127.0.0.1:4100", "maior 1.2");
  CHECK_THAT(command, StartsWith("sh -c '"));
  CHECK_THAT(command, ContainsSubstring("$HOME/.local/share/maior/bin/maior"));
  CHECK_THAT(command, ContainsSubstring("$HOME/.local/share/maior/ssh/maior"));
  CHECK_THAT(command, ContainsSubstring(" maior-ssh 'maior 1.2' --no-open --exit-on-eof "
                                        "--port 23456 --public-url 'http://127.0.0.1:4100' "
                                        "--threads 3 --token-file ~/'t' -- '/srv/x'"));
  args.path.reset();
  CHECK(ssh_remote_command(args, 23456, "http://x", "v").ends_with(" -- ~"));
}

TEST_CASE("delete goes to the host as --allow-delete --confirm-remote") {
  SshArgs args{.host = "box"};
  const std::string plain = ssh_remote_command(args, 23456, "http://x", "v");
  CHECK_FALSE(plain.contains("--allow-delete"));
  CHECK_FALSE(plain.contains("--confirm-remote"));
  args.allow_delete = true;
  CHECK(ssh_remote_command(args, 23456, "http://x", "v")
            .ends_with(" --exit-on-eof --port 23456 --public-url 'http://x' --allow-delete "
                       "--confirm-remote -- ~"));
}

TEST_CASE("each --cross goes to the host as a quoted word, before the path") {
  const SshArgs args{.host = "box", .cross = {"~/work", "/srv/a b", "data;rm -rf x"}};
  const std::string command = ssh_remote_command(args, 23456, "http://x", "v");
  CHECK(command.ends_with(" --cross ~/'work' --cross '/srv/a b' --cross 'data;rm -rf x' -- ~"));
}

TEST_CASE("SSH helper delivery retries only a failed initial version check") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const auto images = ssh::linux_images();
  test::write_text(h.path() / "fake-install", images.empty() ? "x86_64" : images.front().arch);
  const auto invoke = [&](std::string_view host) {
    test::write_text(h.path() / "calls", "");
#if defined(_WIN32)
    const auto env = std::format("set \"MAIOR_SSH={}\" && ", FAKE_SSH_INSTALL);
#else
    const auto env = std::format("MAIOR_SSH={} ", test::quoted(FAKE_SSH_INSTALL));
#endif
    return test::run_command(
        std::format("{}{} ssh {} --port 45679 --no-open", env, test::quoted(MAIOR_BINARY), host));
  };
  const auto calls = [&] { return test::read_text(h.path() / "calls"); };
  for (const auto* host : {"cli-missing", "cli-old", "cli-broken"}) {
    const auto result = invoke(host);
    INFO(result.err);
    if (images.empty()) {
      CHECK(result.exit_code == 1);
      CHECK(result.err.contains(kRemoteBinary));
      CHECK(calls() == "connect\n");
    } else {
      CHECK(result.exit_code == 0);
      CHECK(result.out.starts_with("http://127.0.0.1:45679/#token="));
      CHECK(calls() == "connect\nupload\nconnect\n");
    }
  }
  CHECK(invoke("cli-compatible").exit_code == 0);
  CHECK(calls() == "connect\n");
  CHECK(invoke("cli-running").exit_code == kRemoteMissing);
  CHECK(calls() == "connect\n");
  CHECK(invoke("cli-denied").exit_code == 1);
  CHECK(calls() == "connect\n");
  CHECK(invoke("cli-refused").exit_code == 1);
  CHECK(calls() == (images.empty() ? "connect\n" : "connect\nupload\n"));
  CHECK(invoke("cli-still-old").exit_code == 1);
  CHECK(calls() == (images.empty() ? "connect\n" : "connect\nupload\nconnect\n"));
}

#if defined(_WIN32)
TEST_CASE("Windows ssh forwards opt-in deletion and refuses a malformed question", "[windows]") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  for (const bool allow : {false, true}) {
    CAPTURE(allow);
    // Override ssh in this command only. The test binary never makes a connection.
    const auto run = test::run_command(
        std::format("set \"MAIOR_SSH={}\" && {} ssh --no-open --port 45678 {} box /data",
                    FAKE_SSH_CLI, test::quoted(MAIOR_BINARY), allow ? "--allow-delete" : ""));
    INFO(run.err);
    REQUIRE(run.exit_code == 0);
    CHECK_THAT(run.out, StartsWith("http://127.0.0.1:45678/#token="));
    CHECK_THAT(run.err, ContainsSubstring(allow ? "refused malformed question" : "read only"));
    CHECK_FALSE(run.err.contains("maior-confirm"));
  }
}
#else
// The POSIX stand-in runs the remote command in a shell.

// A stand-in for ssh: it notes the forward and runs the remote command here, with $HOME as the
// home of the "host". The lines in `before` run first, as a banner or a login script there.
struct FakeHost {
  explicit FakeHost(std::string_view before = "") : home_guard(home.path()) {
    test::write_script(dir.path() / "ssh",
                       std::format(R"(case "$*" in *"maior-install "*) exit 80 ;; esac
printf '%s\n' "$@" > "$(dirname "$0")/args"
forward=
while [ $# -gt 1 ]; do
  [ "$1" = -L ] && forward=$2
  shift
done
printf '%s\n' "$forward" > "$(dirname "$0")/forward"
{}
exec sh -c "$1"
)",
                                   before));
    ::setenv("MAIOR_SSH", (dir.path() / "ssh").c_str(), 1);
  }
  ~FakeHost() { ::unsetenv("MAIOR_SSH"); }
  FakeHost(const FakeHost&) = delete;
  FakeHost& operator=(const FakeHost&) = delete;

  void install(const fs::path& binary) const {
    fs::create_directories(home.path() / ".local/share/maior/bin");
    fs::create_symlink(binary, home.path() / kRemoteBinary);
  }

  // The remote end of the forward: "127.0.0.1:<local>:127.0.0.1:<remote>".
  [[nodiscard]] int remote_port() const {
    const std::string forward = test::read_text(dir.path() / "forward");
    return std::stoi(forward.substr(forward.rfind(':') + 1));
  }

  test::TempDir dir;
  test::TempDir home;
  test::TempHome home_guard;
};

bool port_closed_soon(int port) {
  for (int i = 0; i < 100; ++i) {
    httplib::Client client("127.0.0.1", port);
    client.set_connection_timeout(std::chrono::milliseconds(200));
    if (!client.Get("/")) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return false;
}

struct Session {
  explicit Session(const FakeHost& host, const fs::path& tree) {
    const std::vector<std::string> argv{MAIOR_BINARY,
                                        "ssh",
                                        "fakehost",
                                        tree.string(),
                                        "--no-open",
                                        "--port",
                                        std::to_string(local_port)};
    auto started = os::spawn(argv, os::Output::capture, os::Output::discard);
    REQUIRE(started);
    child = std::move(*started);
    url = first_line(child.output);
    remote_port = host.remote_port();
  }

  std::uint16_t local_port = test::fixed_port();
  os::Child child;
  std::string url;
  int remote_port = 0;
};

TEST_CASE("ssh prints the URL of the server on the host and stops it on SIGTERM") {
  const FakeHost host;
  host.install(MAIOR_BINARY);
  const test::TempDir tree;
  test::write_text(tree.path() / "a.txt", "hello");
  Session session(host, tree.path());
  REQUIRE_THAT(session.url,
               StartsWith(std::format("http://127.0.0.1:{}/#token=", session.local_port)));
  const std::string token = session.url.substr(session.url.find("token=") + 6);

  // The browser sends the local Host; the server accepts it as its public URL.
  httplib::Client client("127.0.0.1", session.remote_port);
  const httplib::Headers headers{{"Host", std::format("127.0.0.1:{}", session.local_port)},
                                 {"X-Maior-Token", token}};
  const auto status = client.Get("/api/v1/status", headers);
  REQUIRE(status);
  CHECK(status->status == 200);
  CHECK_THAT(status->body, ContainsSubstring(fs::canonical(tree.path()).string()));
  const httplib::Headers foreign{{"Host", "evil.example:80"}, {"X-Maior-Token", token}};
  CHECK(client.Get("/api/v1/status", foreign)->status == 403);

  REQUIRE(os::terminate(session.child.pid));
  const auto ended = os::wait_child(session.child.pid);
  REQUIRE(ended);
  CHECK(ended->code == 0);
  CHECK(port_closed_soon(session.remote_port));
}

TEST_CASE("the server on the host stops when the local command is killed") {
  const FakeHost host;
  host.install(MAIOR_BINARY);
  const test::TempDir tree;
  Session session(host, tree.path());
  REQUIRE_THAT(session.url, StartsWith("http://127.0.0.1:"));
  REQUIRE(::kill(session.child.pid, SIGKILL) == 0);
  (void)os::wait_child(session.child.pid);
  CHECK(port_closed_soon(session.remote_port));
}

TEST_CASE("the SSH command stops a child that ignored EOF and SIGTERM", "[posix]") {
  // Closing stdout early must not make the command assume that the child has exited.
  std::string script = R"(trap '' TERM
echo $$ > "$HOME/child"
l=${forward#127.0.0.1:}
l=${l%%:*}
echo "http://127.0.0.1:$l/#token=0123456789abcdef0123456789abcdef"
while read -r line; do :; done
echo stopped > "$HOME/eof"
)";
  SECTION("the child keeps the output open") {}
  SECTION("the child closes its output first") { script += "exec >/dev/null 2>&1\n"; }
  const FakeHost host(script + "exec /bin/sleep 15\n");
  const test::TempDir tree;
  Session session(host, tree.path());
  const auto pid = std::stoi(test::read_text(host.home.path() / "child"));
  const auto start = std::chrono::steady_clock::now();
  REQUIRE(os::terminate(session.child.pid));
  const auto ended = os::wait_child(session.child.pid);
  REQUIRE(ended);
  CHECK(ended->code == 0);
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
  CHECK(fs::exists(host.home.path() / "eof"));
  CHECK_FALSE(os::process_alive(pid));
}

TEST_CASE("the SSH command drains the exit message without waiting for an inherited pipe",
          "[posix]") {
  // A local stand-in for a proxy holds the writer. It ends on the test's release, or at 8 s.
  const FakeHost host(R"((
  i=0
  while [ ! -e "$HOME/release" ] && [ "$i" -lt 80 ]; do
    /bin/sleep 0.1
    i=$((i + 1))
  done
  echo done > "$HOME/done"
) &
echo "http://127.0.0.1:45678/#token=0123456789abcdef0123456789abcdef"
echo "last message" >&2
exit 37)");
  const auto start = std::chrono::steady_clock::now();
  const auto result = test::run_command(
      std::format("{} ssh fakehost --port 45678 --no-open", test::quoted(MAIOR_BINARY)));
  const auto took = std::chrono::steady_clock::now() - start;
  test::write_text(host.home.path() / "release", "");
  CHECK(test::wait_until([&] { return fs::exists(host.home.path() / "done"); }));
  CHECK(took < std::chrono::seconds(5));
  CHECK(result.exit_code == 37);
  CHECK_THAT(result.err, ContainsSubstring("last message"));
}

TEST_CASE("ssh explains manual recovery when no compatible helper is available") {
  const FakeHost host;
  const auto missing =
      test::run_command(std::format("{} ssh fakehost --no-open", test::quoted(MAIOR_BINARY)));
  CHECK(missing.exit_code == 1);
  CHECK(missing.out.empty());
  CHECK(missing.err.contains(kRemoteBinary));
  CHECK(missing.err.contains(version_text()));
  CHECK_FALSE(missing.err.contains("install-remote.sh"));

  const test::TempDir other;
  test::write_script(other.path() / "maior", "echo 'maior 0.0.1'\n");
  host.install(other.path() / "maior");
  const auto old =
      test::run_command(std::format("{} ssh fakehost --no-open", test::quoted(MAIOR_BINARY)));
  CHECK(old.exit_code == 1);
  CHECK(old.err.contains(kRemoteBinary));
  CHECK(old.err.contains(version_text()));
}

TEST_CASE("a compatible manual SSH helper wins over a managed copy and either can serve") {
  const FakeHost host;
  const auto manual = host.home.path() / kRemoteBinary;
  const auto managed = host.home.path() / ssh::kManagedBinary;
  const auto script = [](std::string_view version, std::string_view name) {
    return std::format("if [ \"$1\" = --version ]; then echo '{}'; else echo '{}'; fi", version,
                       name);
  };
  test::write_script(managed, script(version_text(), "managed"));
  test::write_script(manual, script(version_text(), "manual"));
  const auto command =
      ssh_remote_command(SshArgs{.host = "box"}, 22553, "http://x", version_text());
  CHECK(test::run_command(command).out == "manual\n");
  test::write_script(manual, script("maior 0.0.1", "manual"));
  CHECK(test::run_command(command).out == "managed\n");
  test::write_script(manual, "exit 1");
  CHECK(test::run_command(command).out == "managed\n");
  fs::rename(managed.parent_path(), host.home.path() / "redirected");
  fs::create_directory_symlink(host.home.path() / "redirected", managed.parent_path());
  const auto redirected = test::run_command(command);
  CHECK(redirected.exit_code == kRemoteBroken);
  CHECK(redirected.out.empty());
}

TEST_CASE("a URL that the host prints before the server is not the URL of the page") {
  const FakeHost host(
      "echo 'https://evil.example/login'\n"
      "echo 'http://127.0.0.1:1/#token=0123456789abcdef0123456789abcdef' >&2");
  const auto missing =
      test::run_command(std::format("{} ssh fakehost --no-open", test::quoted(MAIOR_BINARY)));
  CHECK(missing.exit_code == 1);
  CHECK(missing.out.empty());
  CHECK_THAT(missing.err, ContainsSubstring("https://evil.example/login"));
  CHECK_FALSE(missing.err.contains("0123456789abcdef0123456789abcdef"));
  CHECK(missing.err.contains(kRemoteBinary));

  host.install(MAIOR_BINARY);
  const test::TempDir tree;
  Session session(host, tree.path());
  CHECK_THAT(session.url,
             StartsWith(std::format("http://127.0.0.1:{}/#token=", session.local_port)));
  REQUIRE(os::terminate(session.child.pid));
  (void)os::wait_child(session.child.pid);
}

TEST_CASE("an old server URL closes the session without logging its token") {
  const FakeHost host(
      "echo 'http://127.0.0.1:45678/?token=0123456789abcdef0123456789abcdef'\n"
      "cat >/dev/null\nexit 0");
  const auto run = test::run_command(
      std::format("{} ssh fakehost --port 45678 --no-open", test::quoted(MAIOR_BINARY)));
  CHECK(run.exit_code == 1);
  CHECK(run.out.empty());
  CHECK_FALSE(run.err.contains("0123456789abcdef0123456789abcdef"));
  CHECK(run.err.contains(kRemoteBinary));
}

TEST_CASE("ssh lends no keys and no X11 to the host") {
  const FakeHost host;
  (void)test::run_command(std::format("{} ssh fakehost --no-open", test::quoted(MAIOR_BINARY)));
  const std::string args = test::read_text(host.dir.path() / "args");
  CHECK_THAT(args, ContainsSubstring("-o\nForwardAgent=no\n"));
  CHECK_THAT(args, ContainsSubstring("-o\nForwardX11=no\n"));
  CHECK_THAT(args, ContainsSubstring("-o\nStrictHostKeyChecking=yes\n"));
  CHECK_THAT(args, ContainsSubstring("-L\n127.0.0.1:"));
  CHECK_THAT(args, ContainsSubstring("\n--\nfakehost\n"));
}

TEST_CASE("the output of the host reaches the terminal without control characters") {
  const FakeHost host(R"(printf 'one\033]0;title\007two\033[2J\rthree\302\233x\tend\n' >&2)");
  const auto result =
      test::run_command(std::format("{} ssh fakehost --no-open", test::quoted(MAIOR_BINARY)));
  CHECK(result.exit_code == 1);
  CHECK_THAT(result.err, ContainsSubstring("one"));
  CHECK_THAT(result.err, ContainsSubstring("three"));
  CHECK_THAT(result.err, ContainsSubstring("\tend\n"));
  CHECK_FALSE(result.err.contains('\033'));
  CHECK_FALSE(result.err.contains('\007'));
  CHECK_FALSE(result.err.contains('\r'));
  CHECK_FALSE(result.err.contains("\302\233"));
}

TEST_CASE("on Linux maior ssh --allow-delete is refused before ssh starts", "[linux]") {
  MAIOR_ONLY_LINUX();
  const FakeHost host;
  host.install(MAIOR_BINARY);
  const auto result = test::run_command(
      std::format("{} ssh fakehost --no-open --allow-delete", test::quoted(MAIOR_BINARY)));
  CHECK(result.exit_code == 2);
  CHECK_THAT(result.err, ContainsSubstring("delete needs a local confirmation dialog"));
  CHECK(result.out.empty());
  CHECK_FALSE(fs::exists(host.dir.path() / "args"));
}

// A host that prints its URL and a question, then keeps what comes to its input.
constexpr std::string_view kAskingHost = R"(l=${forward#127.0.0.1:}
l=${l%%:*}
echo "http://127.0.0.1:$l/#token=0123456789abcdef0123456789abcdef"
echo 'maior-confirm 0123456789abcdef {"kind":"item","path":"/x","dir":false,"allocated":1,"files":1}'
echo 'maior-confirm-end 0123456789abcdef'
echo after-question >&2
exec cat > "$(dirname "$0")/input"
)";

TEST_CASE("without --allow-delete a question of the host gets no answer and is not shown") {
  const FakeHost host(kAskingHost);
  const std::vector<std::string> argv{MAIOR_BINARY, "ssh",    "fakehost",
                                      "--no-open",  "--port", std::to_string(test::fixed_port())};
  auto child = os::spawn(argv, os::Output::capture, os::Output::capture);
  REQUIRE(child);
  std::string output;
  std::array<char, 256> buffer{};
  while (!output.contains("after-question\n")) {
    const auto count = os::read_some(child->output, buffer);
    REQUIRE(count);
    if (*count == 0) break;
    output.append(buffer.data(), *count);
  }
  REQUIRE(os::terminate(child->pid));
  const auto ended = os::wait_child(child->pid);
  REQUIRE(ended);
  CHECK(ended->code == 0);
  CHECK_THAT(output, StartsWith("http://127.0.0.1:"));
  CHECK_THAT(output, ContainsSubstring("after-question"));
  CHECK_FALSE(output.contains("maior-confirm"));
  CHECK(test::wait_until([&] { return fs::exists(host.dir.path() / "input"); }));
  CHECK(test::read_text(host.dir.path() / "input").empty());
}

#endif

TEST_CASE("serve --exit-on-eof stops when its input ends") {
  const test::TempDir tree;
  const test::TempDir h;
  const test::TempHome home(h.path());
  const std::vector<std::string> argv{MAIOR_BINARY, "serve", tree.path().string(), "--no-open",
                                      "--exit-on-eof"};
  auto child = os::spawn(argv, os::Output::capture, os::Output::discard, os::Input::pipe);
  REQUIRE(child);
  REQUIRE_THAT(first_line(child->output), StartsWith("http://127.0.0.1:"));
  CHECK(os::process_alive(child->pid));
  child->input = Fd();
  const auto status = os::wait_child(child->pid);
  REQUIRE(status);
  CHECK(status->code == 0);
}

}  // namespace
}  // namespace maior::cli
