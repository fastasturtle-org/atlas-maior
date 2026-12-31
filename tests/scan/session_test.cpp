#include "cli/session.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <format>
#include <random>
#include <thread>

#include "scan/os.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json.h"

namespace maior::os {

TEST_CASE("a local session accepts only its own live endpoint and rejects a second owner") {
  const auto space = std::format("{:08x}{:08x}", std::random_device{}(), std::random_device{}());
  constexpr std::string_view name = "l-1234567890abcdef";
  REQUIRE(local_start_time() != 0);
  const auto before = local_names(space);
  if (!before) FAIL(before.error().message() << " (" << before.error().value() << ")");
  REQUIRE(before);
  REQUIRE(before->empty());
  auto port = bind_local(space, name);
  if (!port) FAIL(port.error().message() << " (" << port.error().value() << ")");
  REQUIRE(port);
  auto other = bind_local(space, name);
  CHECK_FALSE(other);
  if (!other) CHECK(other.error() == std::errc::address_in_use);
  {
    std::jthread listening([&](std::stop_token stop) {
      listen_local(port->endpoint, stop,
                   [](std::string_view request) { return std::string(request); });
    });
    const auto names = local_names(space);
    REQUIRE(names);
    CHECK(std::ranges::contains(*names, name));
    const auto stale = ask_local(space, name, "stale", process_id(), local_start_time() + 1);
    REQUIRE_FALSE(stale);
    CHECK(stale.error() == std::errc::no_such_process);
    constexpr std::size_t limit = 1024 * 1024;
    for (const auto& text :
         {std::string("status"), std::string(80'000, 'x'), std::string(limit, 'x')}) {
      const auto reply = ask_local(space, name, text);
      if (!reply) FAIL(reply.error().message() << " (" << reply.error().value() << ")");
      REQUIRE(reply);
      CHECK(reply->pid == process_id());
      CHECK(reply->started == local_start_time());
      CHECK(reply->body == text);
    }
    CHECK_FALSE(ask_local(space, name, std::string(limit + 1, 'x')));
  }
  close_local(*port);
  const auto after = local_names(space);
  REQUIRE(after);
  CHECK(after->empty());
  CHECK_FALSE(ask_local(space, name, "status"));
}

#if !defined(_WIN32)
TEST_CASE("a private session publishes a listening socket and never removes a regular file",
          "[posix][startup]") {
  const auto space = std::format("{:08x}{:08x}", std::random_device{}(), std::random_device{}());
  constexpr std::string_view name = "l-1234567890abcdef";
  auto port = bind_local(space, name);
  REQUIRE(port);
  const std::filesystem::path path(port->path);
  auto pending = path;
  pending.replace_extension(".bind");
  CHECK(std::filesystem::is_socket(path));
  CHECK(test::file_mode(path) == 0600);
  CHECK_FALSE(std::filesystem::exists(pending));
  close_local(*port);
  for (const auto& entry : {pending, path}) {
    test::write_text(entry, "preserve");
    const auto attempt = bind_local(space, name);
    CHECK_FALSE(attempt);
    if (!attempt) CHECK(attempt.error() == std::errc::permission_denied);
    CHECK(test::read_text(entry) == "preserve");
    std::filesystem::remove(entry);
  }
}
#endif

TEST_CASE("session discovery rejects a forged pid, process lifetime or root") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::require_test_home();
  const auto space = cli::session_space();
  const auto path = h.path().generic_string();
  const auto name = cli::session_tree(path);
  REQUIRE_FALSE(space.empty());
  for (const std::string_view invalid : {"pid", "started", "root", "instance"}) {
    auto port = bind_local(space, name);
    REQUIRE(port);
    {
      std::jthread listening([&](std::stop_token stop) {
        listen_local(port->endpoint, stop, [&](std::string_view protocol) {
          JsonWriter writer(JsonWriter::Style::compact);
          writer.begin_object();
          writer.key("protocol");
          writer.string(protocol);
          writer.key("pid");
          writer.signed_integer(process_id() + (invalid == "pid" ? 1 : 0));
          writer.key("started");
          writer.integer(local_start_time() + (invalid == "started" ? 1 : 0));
          writer.key("instance");
          writer.string(invalid == "instance" ? "" : "0123456789abcdef0123456789abcdef");
          cli::write_session(writer, {.tree = name,
                                      .root = invalid == "root" ? path + "/different" : path,
                                      .mode = "desktop",
                                      .state = "ready",
                                      .scan = 7});
          writer.end_object();
          return writer.text();
        });
      });
      const auto rejected = cli::read_session(name);
      REQUIRE_FALSE(rejected);
      CHECK(rejected.error().error == "unverified_session");
    }
    close_local(*port);
  }
}

}  // namespace maior::os
