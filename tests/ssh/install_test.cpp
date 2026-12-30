#include "ssh/install.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

#include "scan/os.h"
#include "ssh/install_internal.h"
#include "ssh/remote_command.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "support/wait.h"

namespace maior::ssh {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace std::string_view_literals;

constexpr std::string_view kHash =
    "16c19223fab1981d70747f48cf1d96330f9c28f1976177b339a75778e005994b";
constexpr std::array kSamples{LinuxImage{"x86_64", kHash, "intel\0\1\n\r\032data"sv},
                              LinuxImage{"aarch64", kHash, "arm\0\n\1\377"sv}};

struct InstallFixture {
  test::TempDir dir;
  test::TempHome home{dir.path()};

  InstallFixture() { test::write_text(dir.path() / "fake-install", "test"); }

  auto run(const std::string& host, std::span<const LinuxImage> images = kSamples,
           std::stop_token stop = {}, std::chrono::milliseconds timeout = 5s) const {
    return detail::install_images(FAKE_SSH_INSTALL, host, stop, images, timeout);
  }
};

TEST_CASE("helper transfer selects one binary and uses a strict, noninteractive SSH connection") {
  const InstallFixture f;
  for (const auto& image : kSamples) {
    const auto host = image.arch == "x86_64" ? "intel" : "arm";
    const auto result = f.run(host);
    INFO((result ? "" : result.error()));
    REQUIRE(result);
    CHECK(test::read_text(f.dir.path() / "received") == image.bytes);
    const auto args = test::read_text(f.dir.path() / "args");
    for (const char* setting :
         {"BatchMode=yes", "StrictHostKeyChecking=yes", "ForwardAgent=no", "ForwardX11=no",
          "PermitLocalCommand=no", "ControlPath=none", "ClearAllForwardings=yes",
          "UpdateHostKeys=no", "AddKeysToAgent=no"})
      CHECK(args.contains(std::string("-o\n") + setting + "\n"));
    CHECK(args.contains(std::string("\n--\n") + host + "\nsh -c "));
    CHECK(args.contains(version_text()));
    CHECK(args.contains(kHash));
    CHECK_FALSE(args.contains(image.bytes));
    CHECK_FALSE(args.contains(kRemoteBinary));
    CHECK_FALSE(args.contains("--allow-delete"));
    CHECK_FALSE(args.contains("token"));
  }
}

TEST_CASE("no transfer starts without trusted local inputs and a bundled helper") {
  const InstallFixture f;
  std::stop_source cancelled;
  cancelled.request_stop();
  CHECK_FALSE(f.run("intel", kSamples, cancelled.get_token()));
  CHECK_FALSE(f.run("-option"));
  CHECK_FALSE(f.run("intel", {}));
  constexpr std::array invalid{LinuxImage{"x86_64", "not a digest", "data"},
                               LinuxImage{"unknown", kHash, "data"}};
  CHECK_FALSE(f.run("intel", invalid));
  CHECK_FALSE(fs::exists(f.dir.path() / "args"));
  CHECK_FALSE(fs::exists(f.dir.path() / "received"));
}

TEST_CASE("unknown architecture and failed verification never count as a successful install") {
  const InstallFixture f;
  CHECK_FALSE(f.run("arm", std::span{kSamples}.first(1)));
  CHECK(test::read_text(f.dir.path() / "received").empty());
  CHECK_FALSE(f.run("unknown"));
  CHECK(test::read_text(f.dir.path() / "received").empty());
  for (const auto* host : {"unsupported", "denied", "checksum", "version"}) {
    const auto result = f.run(host);
    REQUIRE_FALSE(result);
    CHECK_FALSE(result.error().contains("private diagnostic"));
  }
}

TEST_CASE("cancellation and timeout release a blocked SSH upload") {
  const InstallFixture f;
  const std::string large(2 * 1024 * 1024, 'x');
  const std::array image{LinuxImage{"x86_64", kHash, large}};
  std::stop_source stop;
  bool stalled = false;
  std::jthread cancel([&] {
    stalled = test::wait_until([&] { return fs::exists(f.dir.path() / "stalled"); }, 3s);
    stop.request_stop();
  });
  const auto cancelled = f.run("stalled", image, stop.get_token());
  cancel.join();
  CHECK(stalled);
  REQUIRE_FALSE(cancelled);
  CHECK(cancelled.error().contains("cancelled"));
  const auto timeout = f.run("stalled", image, {}, 150ms);
  REQUIRE_FALSE(timeout);
  CHECK(timeout.error().contains("timed out"));
  CHECK_FALSE(fs::exists(f.dir.path() / "received"));
}

#if defined(__linux__)
// The script and its SHA-256 form a disposable helper that only reports a fixture version.
constexpr std::string_view kHelper =
    "#!/bin/sh\n[ \"$1\" = --version ] || exit 1\ncat \"$HOME/expected\"\n";

struct ShellFixture : InstallFixture {
  fs::path binary = dir.path() / kManagedBinary;
  fs::path manual = dir.path() / kRemoteBinary;
  fs::path client = dir.path() / "ssh";

  ShellFixture() {
    test::write_script(client, "while [ $# -gt 1 ]; do shift; done\nexec /bin/sh -c \"$1\"");
    test::write_text(dir.path() / "expected", version_text());
    test::write_text(manual, "manual");
    for (auto path = manual.parent_path(); path != dir.path().parent_path();
         path = path.parent_path())
      test::set_file_mode(path, 0700);
  }

  auto install(std::string_view bytes = kHelper) const {
    const std::array images{LinuxImage{"x86_64", kHash, bytes},
                            LinuxImage{"aarch64", kHash, bytes}};
    return detail::install_images(client.string(), "fixture", {}, images, 5s);
  }
};

TEST_CASE("the Linux script publishes only a verified file and keeps the previous copy",
          "[linux]") {
  const ShellFixture f;
  const auto installed = f.install();
  INFO((installed ? "" : installed.error()));
  REQUIRE(installed);
  CHECK(test::read_text(f.binary) == kHelper);
  CHECK(test::file_mode(f.binary) == 0700);
  test::write_text(f.binary, "previous");
  SECTION("truncated bytes") {
    CHECK_FALSE(f.install(kHelper.substr(0, kHelper.size() - 3)));
    CHECK(test::read_text(f.binary) == "previous");
  }
  SECTION("version mismatch") {
    test::write_text(f.dir.path() / "expected", "maior 0.0.1");
    CHECK_FALSE(f.install());
    CHECK(test::read_text(f.binary) == "previous");
  }
  SECTION("link to a manual file") {
    fs::remove(f.binary);
    fs::create_symlink(f.manual, f.binary);
    CHECK_FALSE(f.install());
    CHECK(fs::is_symlink(f.binary));
  }
  SECTION("second hard link") {
    fs::create_hard_link(f.binary, f.dir.path() / "link");
    CHECK_FALSE(f.install());
    CHECK(test::read_text(f.binary) == "previous");
  }
  SECTION("another valid delivery") {
    REQUIRE(f.install());
    CHECK(test::read_text(f.binary) == kHelper);
  }
  SECTION("simultaneous deliveries publish complete copies") {
    bool second = false;
    std::jthread peer([&] { second = f.install().has_value(); });
    const auto first = f.install();
    peer.join();
    REQUIRE(first);
    REQUIRE(second);
    CHECK(test::read_text(f.binary) == kHelper);
  }
  CHECK(test::read_text(f.manual) == "manual");
  for (const auto& entry : fs::directory_iterator(f.binary.parent_path()))
    CHECK(entry.path() == f.binary);
}

TEST_CASE("the Linux installer refuses a redirected managed directory", "[linux]") {
  const ShellFixture f;
  fs::create_directory_symlink(f.manual.parent_path(), f.binary.parent_path());
  CHECK_FALSE(f.install());
  CHECK(test::read_text(f.manual) == "manual");
}

TEST_CASE("a previous Linux helper keeps running while the managed file is replaced", "[linux]") {
  const ShellFixture f;
  test::write_script(f.binary,
                     "echo running > \"$HOME/running\"\nread -r line || exit 1\necho old");
  test::set_file_mode(f.binary.parent_path(), 0700);
  const std::array args{f.binary.string()};
  auto child = os::spawn(args, os::Output::capture, os::Output::discard, os::Input::pipe);
  REQUIRE(child);
  const bool running = test::wait_until([&] { return fs::exists(f.dir.path() / "running"); }, 3s);
  const auto installed = f.install();
  const auto released = os::write_all(child->input, "continue\n");
  child->input = Fd{};
  const auto output = os::read_all(child->output);
  const auto status = os::wait_child(child->pid);
  REQUIRE(running);
  REQUIRE(installed);
  REQUIRE(released);
  REQUIRE(output);
  CHECK(*output == "old\n");
  REQUIRE(status);
  CHECK(status->code == 0);
  CHECK(test::read_text(f.binary) == kHelper);
}

TEST_CASE("group-writable Linux state requires a private ancestor", "[linux]") {
  const ShellFixture f;
  test::set_file_mode(f.dir.path() / ".local/share", 0775);
  SECTION("the private home prevents traversal by the group") { REQUIRE(f.install()); }
  SECTION("the shared path is refused before writing") {
    test::set_file_mode(f.dir.path(), 0750);
    test::set_file_mode(f.dir.path() / ".local", 0755);
    CHECK_FALSE(f.install());
    CHECK_FALSE(fs::exists(f.binary.parent_path()));
  }
}
#endif

}  // namespace
}  // namespace maior::ssh
