#include <httplib.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include "removal/channel.h"
#include "scan/os.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/ports.h"
#include "support/temp_dir.h"
#include "support/wait.h"

// These tests speak the confirmation channel to the real binary: they delete only in the temp
// folders that they make.
namespace maior {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

class Lines {
 public:
  explicit Lines(Fd fd) : fd_(std::move(fd)) {}
  // The next line, or "" at the end of the output.
  std::string next() {
    std::array<char, 4096> buffer{};
    while (!pending_.contains('\n')) {
      const auto count = os::read_some(fd_, buffer);
      if (!count || *count == 0) {
        std::string rest = std::move(pending_);
        pending_.clear();
        return rest;
      }
      pending_.append(buffer.data(), *count);
    }
    const std::size_t end = pending_.find('\n');
    std::string line = pending_.substr(0, end);
    pending_.erase(0, end + 1);
    return line;
  }

 private:
  Fd fd_;
  std::string pending_;
};

// maior serve with the channel on a temp tree with a folder of 3 files.
struct ChannelServer {
  ChannelServer() : home_guard(home.path()) {
    for (const char* name : {"a", "b", "c"}) test::write_text(tree.path() / "cache" / name, "x");
    test::write_text(tree.path() / "keep.txt", "y");
    const std::vector<std::string> argv{
        MAIOR_BINARY,        "serve",         tree.path().string(), "--allow-delete",
        "--confirm-remote",  "--exit-on-eof", "--no-open",          "--port",
        std::to_string(port)};
    auto started = os::spawn(argv, os::Output::capture, os::Output::discard, os::Input::pipe);
    REQUIRE(started);
    pid = started->pid;
    input = std::move(started->input);
    output.emplace(std::move(started->output));
    const std::string url = output->next();
    REQUIRE_THAT(url, StartsWith("http://127.0.0.1:"));
    auth = {{"X-Maior-Token", url.substr(url.find("token=") + 6)}};
    REQUIRE(test::wait_until([&] {
      const auto status = client.Get("/api/v1/status", auth);
      return status && *test::json(*status).find("state")->string() == "ready";
    }));
  }
  ~ChannelServer() {
    if (pid > 0) {
      (void)os::terminate(pid);
      (void)os::wait_child(pid);
    }
  }
  ChannelServer(const ChannelServer&) = delete;
  ChannelServer& operator=(const ChannelServer&) = delete;

  void send(std::string_view line) const {
    REQUIRE(os::write_all(input, std::string(line) + '\n'));
  }

  // Posts the delete of the folder and gives the id of its question line.
  std::string delete_cache() {
    const std::string path = fs::canonical(tree.path() / "cache").generic_string();
    const auto node = client.Get("/api/v1/resolve", httplib::Params{{"path", path}}, auth);
    REQUIRE(node);
    REQUIRE(node->status == 200);
    const JsonValue body = test::json(*node);
    const auto id = body.find("id")->number()->count;
    const auto scan = body.find("scan_id")->number()->count;
    REQUIRE(id);
    REQUIRE(scan);
    const auto posted = client.Post(std::format("/api/v1/delete?id={}&scan={}", *id, *scan), auth,
                                    "", "text/plain");
    REQUIRE(posted);
    INFO(posted->body);
    REQUIRE(posted->status == 202);
    const std::string line = output->next();
    REQUIRE_THAT(line, StartsWith("maior-confirm "));
    const std::string question_id = line.substr(14, 16);
    CHECK(removal::channel_id(question_id));
    CHECK(line == std::format("maior-confirm {} {{\"kind\":\"item\",\"path\":\"{}\",\"dir\":true,",
                              question_id, path) +
                      line.substr(line.find("\"allocated\"")));
    CHECK_THAT(line, ContainsSubstring(R"("files":3})"));
    return question_id;
  }

  std::string delete_state() {
    const auto progress = client.Get("/api/v1/delete", auth);
    REQUIRE(progress);
    return *test::json(*progress).find("state")->string();
  }

  test::TempDir tree;
  test::TempDir home;
  test::TempHome home_guard;
  std::uint16_t port = test::fixed_port();
  httplib::Client client{"127.0.0.1", port};
  httplib::Headers auth;
  int pid = 0;
  Fd input;
  std::optional<Lines> output;
};

TEST_CASE("yes through the channel removes the folder", "[posix]") {
  ChannelServer server;
  const std::string id = server.delete_cache();
  CHECK(server.delete_state() == "confirming");
  server.send(std::format("confirm {} remove", id));
  CHECK(test::wait_until([&] { return server.delete_state() == "done"; }));
  CHECK_FALSE(fs::exists(server.tree.path() / "cache"));
  CHECK(fs::exists(server.tree.path() / "keep.txt"));
}

TEST_CASE("an answer with another id removes nothing", "[posix]") {
  ChannelServer server;
  const std::string id = server.delete_cache();
  server.send("confirm 0000000000000000 remove");
  server.send(std::format("confirm {} yes", id));
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  CHECK(server.delete_state() == "confirming");
  CHECK(fs::exists(server.tree.path() / "cache/a"));
  server.send(std::format("confirm {} keep", id));
  CHECK(test::wait_until([&] { return server.delete_state() == "cancelled"; }));
  CHECK(server.output->next() == std::format("maior-confirm-end {}", id));
  CHECK(fs::exists(server.tree.path() / "cache/c"));
}

TEST_CASE("an answer before the question is not its answer", "[posix]") {
  ChannelServer server;
  server.send("confirm 0123456789abcdef remove");
  const std::string id = server.delete_cache();
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  CHECK(server.delete_state() == "confirming");
  CHECK(fs::exists(server.tree.path() / "cache/b"));
  server.send(std::format("confirm {} remove", id));
  CHECK(test::wait_until([&] { return server.delete_state() == "done"; }));
  CHECK_FALSE(fs::exists(server.tree.path() / "cache"));
}

TEST_CASE("the end of the input keeps everything and stops the server", "[posix]") {
  ChannelServer server;
  const std::string id = server.delete_cache();
  server.input = Fd();
  CHECK(server.output->next() == std::format("maior-confirm-end {}", id));
  const auto status = os::wait_child(server.pid);
  server.pid = 0;
  REQUIRE(status);
  CHECK(status->code == 0);
  for (const char* name : {"cache/a", "cache/b", "cache/c", "keep.txt"}) {
    CHECK(fs::exists(server.tree.path() / name));
  }
}

TEST_CASE("serve with the channel needs --exit-on-eof and --no-open") {
  const test::TempDir tree;
  const test::TempDir h;
  const test::TempHome home(h.path());
  const auto run =
      test::run_command(std::format("{} serve {} --no-open --allow-delete --confirm-remote",
                                    test::quoted(MAIOR_BINARY), test::quoted(tree.path())));
  CHECK(run.exit_code == 2);
  CHECK_THAT(run.err, ContainsSubstring("'--confirm-remote' needs"));
  CHECK(run.out.empty());
}

}  // namespace
}  // namespace maior
