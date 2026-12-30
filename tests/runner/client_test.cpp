#include "runner/client.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>

#include "runner/probe.h"
#include "runner_env.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::runner {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using namespace std::chrono_literals;

constexpr auto kLimit = 30s;

// A home with a fake installed runner; the launcher runs the real runner binary on it.
struct ClientEnv {
  ClientEnv() : paths(Paths::for_home(home.path())) {
    test::fake_install(paths);
    fs::create_directories(protected_dir(home.path()));
  }

  [[nodiscard]] Launcher runner_launcher() const {
    const auto script = home.path() / "launch-runner";
    maior::test::write_script(
        script,
        std::format("exec {} --state-dir {} --home {}", maior::test::quoted(MAIOR_RUNNER_BINARY),
                    maior::test::quoted(paths.state_dir), maior::test::quoted(home.path())));
    return Launcher{.program = script};
  }

  [[nodiscard]] Launcher script_launcher(std::string_view body) const {
    const auto script = home.path() / "launcher";
    maior::test::write_script(script, body);
    return Launcher{.program = script};
  }

  maior::test::TempDir home;
  Paths paths;
};

TEST_CASE("a scan through the runner equals a direct scan") {
  const ClientEnv env;
  const maior::test::TempDir tree;
  maior::test::write_file(tree.path() / "x" / "y" / "a", 20000);
  maior::test::write_text(tree.path() / "b", "abc");
  const auto r =
      call(env.paths, env.runner_launcher(),
           ScanRequest{.path = tree.path(), .files = 1, .threads = std::nullopt}, kLimit);
  REQUIRE(r);
  CHECK(r->ok);
  const auto direct = scan(tree.path(), ScanOptions{});
  REQUIRE(direct);
  CHECK(r->scan->root == direct->root().total);
  CHECK(r->full_disk_access == true);
  CHECK_FALSE(fs::exists(env.paths.state_file(kRequestFile)));
  CHECK_FALSE(fs::exists(env.paths.state_file(kLockFile)));
}

TEST_CASE("a probe through the runner") {
  const ClientEnv env;
  const auto r = call(env.paths, env.runner_launcher(), ProbeRequest{}, kLimit);
  REQUIRE(r);
  CHECK(r->ok);
  CHECK(r->access->runner_can_list);
  CHECK(r->access->child_du_can_read);
}

TEST_CASE("a failure of the runner is returned") {
  const ClientEnv env;
  const auto r =
      call(env.paths, env.runner_launcher(), ScanRequest{.path = "/no/such/dir/for/maior"}, kLimit);
  REQUIRE(r);
  CHECK_FALSE(r->ok);
  CHECK_THAT(*r->error, ContainsSubstring("cannot scan"));
}

TEST_CASE("no answer in time is a timeout") {
  const ClientEnv env;
  const auto r = call(env.paths, Launcher{.program = "/usr/bin/true"}, ProbeRequest{}, 300ms);
  REQUIRE_FALSE(r);
  CHECK_THAT(r.error(), ContainsSubstring("the runner did not finish in 0.3 s"));
  CHECK_FALSE(fs::exists(env.paths.state_file(kRequestFile)));
}

TEST_CASE("a launcher failure is reported") {
  const ClientEnv env;
  const auto r = call(env.paths, env.script_launcher("echo 'no such job' >&2; exit 3"),
                      ProbeRequest{}, kLimit);
  REQUIRE_FALSE(r);
  CHECK_THAT(r.error(), ContainsSubstring("the runner did not start"));
  CHECK_THAT(r.error(), ContainsSubstring("(exit code 3): no such job"));
  CHECK_FALSE(fs::exists(env.paths.state_file(kRequestFile)));
}

TEST_CASE("a held lock makes the client give up before it writes") {
  const ClientEnv env;
  maior::test::write_text(env.paths.state_file(kLockFile), std::to_string(os::process_id()));
  const auto r = call(env.paths, env.runner_launcher(), ProbeRequest{}, kLimit);
  REQUIRE_FALSE(r);
  CHECK_THAT(r.error(), ContainsSubstring("busy"));
  CHECK_FALSE(fs::exists(env.paths.state_file(kRequestFile)));
}

TEST_CASE("a waiting request makes the client busy, an old one is dropped") {
  const ClientEnv env;
  const auto waiting = env.paths.state_file(kRequestFile);
  maior::test::write_text(waiting, R"({"op":"scan","path":"/x"})");
  const auto r = call(env.paths, env.runner_launcher(), ProbeRequest{}, kLimit);
  REQUIRE_FALSE(r);
  CHECK_THAT(r.error(), ContainsSubstring("another request is waiting"));
  CHECK(maior::test::read_text(waiting) == R"({"op":"scan","path":"/x"})");

  fs::last_write_time(waiting, fs::file_time_type::clock::now() - 1min);
  const auto later = call(env.paths, env.runner_launcher(), ProbeRequest{}, kLimit);
  REQUIRE(later);
  CHECK(later->op == "probe");
}

TEST_CASE("a missing runner gives the install hint and writes nothing") {
  const maior::test::TempDir home;
  const Paths paths = Paths::for_home(home.path());
  const auto r = call(paths, Launcher{}, ProbeRequest{}, kLimit);
  REQUIRE_FALSE(r);
  CHECK_THAT(r.error(), ContainsSubstring("the runner is not installed"));
  CHECK_THAT(r.error(), ContainsSubstring("scripts/install-runner.sh"));
  CHECK_THAT(r.error(), ContainsSubstring("docs/runner.md"));
  CHECK_FALSE(fs::exists(paths.state_dir));

  maior::test::write_text(paths.executable(), "");
  const auto no_plist = call(paths, Launcher{}, ProbeRequest{}, kLimit);
  REQUIRE_FALSE(no_plist);
  CHECK_THAT(no_plist.error(), ContainsSubstring(paths.plist().string() + " is missing"));
}

}  // namespace
}  // namespace maior::runner
