#include <httplib.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "runner/paths.h"
#include "runner/serve.h"
#include "runner_env.h"
#include "scan/os.h"
#include "support/files.h"
#include "support/ports.h"
#include "support/system.h"
#include "support/wait.h"

namespace maior::runner {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

// A runner on a thread of the test, serving with the real maior binary, and a stand-in client
// process whose end the runner watches.
class ServingRunner {
 public:
  explicit ServingRunner(const test::RunnerEnv& env, std::string path = {},
                         std::string_view more_fields = {})
      : home_(env.home.path()), env_(env) {
    context_ = env.context;
    context_.maior_bin = MAIOR_BINARY;
    auto client = os::spawn(std::vector<std::string>{"/bin/sleep", "60"}, os::Output::discard,
                            os::Output::discard);
    REQUIRE(client);
    client_pid = client->pid;
    if (path.empty()) path = env.tree.path().string();
    maior::test::write_text(env.state.path() / kRequestFile,
                            std::format(R"({{"op":"serve","path":"{}","client_pid":{}{}}})", path,
                                        client_pid, more_fields));
    thread_ = std::thread([this] { outcome_ = serve(context_); });
  }
  ServingRunner(const ServingRunner&) = delete;
  ServingRunner& operator=(const ServingRunner&) = delete;
  ~ServingRunner() {
    if (os::process_alive(client_pid)) end_client();
    if (thread_.joinable()) thread_.join();
  }

  // The result file, once the runner has written it.
  Response result() {
    const fs::path file = env_.state.path() / kResultFile;
    REQUIRE(maior::test::wait_until([&] { return fs::exists(file); }));
    auto response = parse_response(maior::test::read_text(file));
    REQUIRE(response);
    return *response;
  }

  void end_client() {
    (void)os::terminate(client_pid);
    (void)os::wait_child(client_pid);
  }

  std::expected<Response, std::string> finish() {
    thread_.join();
    return outcome_;
  }

  int client_pid = 0;

 private:
  maior::test::TempHome home_;
  const test::RunnerEnv& env_;
  Context context_;
  std::thread thread_;
  std::expected<Response, std::string> outcome_ = std::unexpected("not run");
};

bool gone(int pid) {
  return maior::test::wait_until([pid] { return !os::process_alive(pid); });
}

TEST_CASE("the runner serves until the client is gone") {
  const test::RunnerEnv env;
  ServingRunner runner(env);
  const Response r = runner.result();
  REQUIRE(r.ok);
  CHECK(r.op == "serve");
  CHECK(r.full_disk_access == true);
  REQUIRE(r.serve);
  CHECK_THAT(r.serve->url, StartsWith("http://127.0.0.1:"));
  CHECK(os::process_alive(r.serve->pid));
  CHECK(fs::exists(env.state.path() / kLockFile));

  const std::string& url = r.serve->url;
  httplib::Client client("127.0.0.1", std::stoi(url.substr(url.find(':', 5) + 1)));
  const httplib::Headers auth{{"X-Maior-Token", url.substr(url.find("token=") + 6)}};
  const auto status = client.Get("/api/v1/status", auth);
  REQUIRE(status);
  CHECK(status->status == 200);
  CHECK_THAT(status->body, ContainsSubstring(env.tree.path().string()));

  // A second request finds the runner busy.
  maior::test::write_text(env.state.path() / kRequestFile, R"({"op":"probe"})");
  const auto second = serve(env.context);
  REQUIRE_FALSE(second);
  CHECK_THAT(second.error(), ContainsSubstring("busy"));
  fs::remove(env.state.path() / kRequestFile);

  runner.end_client();
  const auto done = runner.finish();
  REQUIRE(done);
  CHECK(done->ok);
  CHECK(gone(r.serve->pid));
  CHECK_FALSE(fs::exists(env.state.path() / kLockFile));
}

TEST_CASE("the runner ends when the server ends") {
  const test::RunnerEnv env;
  ServingRunner runner(env);
  const Response r = runner.result();
  REQUIRE(r.serve);
  REQUIRE(os::terminate(r.serve->pid));
  const auto done = runner.finish();
  REQUIRE(done);
  CHECK(os::process_alive(runner.client_pid));
  CHECK_FALSE(fs::exists(env.state.path() / kLockFile));
}

TEST_CASE("the runner gives the server the port, the public URL and the token") {
  const test::RunnerEnv env;
  const int port = maior::test::fixed_port();
  const std::string token(40, 't');
  ServingRunner runner(
      env, {},
      std::format(R"(,"port":{},"public_url":"http://maior.localhost:1355","token":"{}")", port,
                  token));
  const Response r = runner.result();
  REQUIRE(r.ok);
  REQUIRE(r.serve);
  CHECK(r.serve->url == "http://maior.localhost:1355/#token=" + token);
  CHECK_FALSE(fs::exists(env.state.path() / kTokenFile));

  httplib::Client client("127.0.0.1", port);
  const httplib::Headers proxied{{"X-Maior-Token", token}, {"Host", "maior.localhost:1355"}};
  const auto status = client.Get("/api/v1/status", proxied);
  REQUIRE(status);
  CHECK(status->status == 200);

  runner.end_client();
  REQUIRE(runner.finish());
  CHECK(gone(r.serve->pid));
}

TEST_CASE("the runner passes allow_delete to the server", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::RunnerEnv env;
  const int port = maior::test::fixed_port();
  const std::string token(40, 't');
  ServingRunner runner(env, {},
                       std::format(R"(,"port":{},"token":"{}","allow_delete":true)", port, token));
  const Response r = runner.result();
  REQUIRE(r.ok);
  REQUIRE(r.serve);
  httplib::Client client("127.0.0.1", port);
  const auto status = client.Get("/api/v1/status", httplib::Headers{{"X-Maior-Token", token}});
  REQUIRE(status);
  CHECK_THAT(status->body, ContainsSubstring(R"("delete_enabled":true)"));
  runner.end_client();
  REQUIRE(runner.finish());
  CHECK(gone(r.serve->pid));
}

TEST_CASE("the runner gives the server each --cross path as one word") {
  const test::RunnerEnv env;
  const int port = maior::test::fixed_port();
  const std::string token(40, 't');
  ServingRunner runner(env, {},
                       std::format(R"(,"port":{},"token":"{}","cross":["{}/a","/--no such"])", port,
                                   token, env.tree.path().string()));
  const Response r = runner.result();
  REQUIRE(r.ok);
  REQUIRE(r.serve);
  runner.end_client();
  REQUIRE(runner.finish());
  CHECK(gone(r.serve->pid));
}

TEST_CASE("without allow_delete the server has delete off") {
  const test::RunnerEnv env;
  const int port = maior::test::fixed_port();
  const std::string token(40, 't');
  ServingRunner runner(env, {}, std::format(R"(,"port":{},"token":"{}")", port, token));
  const Response r = runner.result();
  REQUIRE(r.ok);
  REQUIRE(r.serve);
  httplib::Client client("127.0.0.1", port);
  const auto status = client.Get("/api/v1/status", httplib::Headers{{"X-Maior-Token", token}});
  REQUIRE(status);
  CHECK_THAT(status->body, ContainsSubstring(R"("delete_enabled":false)"));
  runner.end_client();
  REQUIRE(runner.finish());
  CHECK(gone(r.serve->pid));
}

TEST_CASE("a bad token is reported by the server and leaves no token file") {
  const test::RunnerEnv env;
  ServingRunner runner(env, {}, R"(,"token":"short")");
  const Response r = runner.result();
  CHECK_FALSE(r.ok);
  CHECK_THAT(*r.error, ContainsSubstring("ended before it printed its URL"));
  REQUIRE(runner.finish());
  CHECK_FALSE(fs::exists(env.state.path() / kTokenFile));
}

TEST_CASE("a server that cannot start is reported") {
  const test::RunnerEnv env;
  ServingRunner runner(env, "/no/such/dir/for/maior");
  const Response r = runner.result();
  CHECK_FALSE(r.ok);
  CHECK_FALSE(r.serve);
  CHECK_THAT(*r.error, ContainsSubstring("ended before it printed its URL"));
  const auto done = runner.finish();
  REQUIRE(done);
  CHECK_FALSE(done->ok);
  CHECK_FALSE(fs::exists(env.state.path() / kLockFile));
}

}  // namespace
}  // namespace maior::runner
