#include "ssh/checks.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <string>
#include <vector>

#include "api/source_body.h"
#include "scan/os.h"
#include "server/ssh_sources.h"
#include "server/ssh_tunnel.h"
#include "ssh/host_list.h"
#include "ssh/remote_command.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json.h"
#include "util/json_value.h"

namespace maior::ssh {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("a host is a plain name, never an option or a shell word") {
  for (const char* host :
       {"box", "build-host", "user@build-host", "10.0.0.7", "::1", "a_b.c", "host:2222"}) {
    INFO(host);
    CHECK(valid_host(host));
  }
  for (const std::string& host :
       {std::string(""), std::string("-oProxyCommand=x"), std::string("-v"), std::string("a b"),
        std::string("a\tb"), std::string("a\nb"), std::string("a\x01"), std::string("it's"),
        std::string("a;b"), std::string("$(id)"), std::string("`id`"), std::string("a@b@c"),
        std::string("a/b"), std::string("a\0b", 3), std::string(256, 'a')}) {
    INFO(host);
    CHECK_FALSE(valid_host(host));
  }
  CHECK(valid_host(std::string(255, 'a')));
}

TEST_CASE("a remote path is ~, starts with ~/ or /, and has no control character") {
  for (const char* path : {"~", "~/", "~/work", "/srv/a b", "/srv/it's", "/srv/$(id);x", "/"}) {
    INFO(path);
    CHECK(valid_remote_path(path));
  }
  for (const std::string& path :
       {std::string(""), std::string("work"), std::string("~other"), std::string("-x"),
        std::string("/a\nb"), std::string("/a\rb"), std::string("/a\x1b[2J"),
        std::string("/a\0b", 4), std::string("/\xc2\x9b"), "/" + std::string(4096, 'a')}) {
    INFO(path);
    CHECK_FALSE(valid_remote_path(path));
  }
  CHECK(valid_remote_path("/" + std::string(4095, 'a')));
}

TEST_CASE("the tree id is h- and 10 hex digits of the host and the path") {
  const std::string id = tree_id("box", "~/work");
  CHECK(valid_tree_id(id));
  CHECK(id.size() == 12);
  CHECK(id == tree_id("box", "~/work"));
  CHECK(id != tree_id("box", "~/work2"));
  CHECK(id != tree_id("box2", "~/work"));
  // The zero byte between them: "ab" + "c" is not "a" + "bc".
  CHECK(tree_id("ab", "/c") != tree_id("a", "b/c"));
  // FNV-1a 64 of "box\0~/work", its top 40 bits.
  CHECK(id == "h-52133d3958");
  CHECK_FALSE(valid_tree_id("h-0000000000a"));
  CHECK_FALSE(valid_tree_id("h-00000000AB"));
  CHECK_FALSE(valid_tree_id("x-0000000000"));
  CHECK(valid_tree_id("h-0000000000"));
}

// Mode 0644 whatever the umask: the host list refuses a file that others may change.
void write_config(const fs::path& path, std::string_view text) {
  test::write_text(path, text);
  test::set_file_mode(path, 0644);
}

struct SshHome {
  void write(const std::string& name, std::string_view text) const {
    write_config(dir.path() / ".ssh" / name, text);
  }
  test::TempDir dir;
};

TEST_CASE("the host list has the plain names of Host lines, each once") {
  const SshHome home;
  home.write("config",
             "# a comment\n"
             "Host build-host *.lan !x\n"
             "  HostName 10.0.0.7\n"
             "host=lower other-host build-host\n"
             "Host -oProxyCommand=x a;b box?\n"
             "Match host foo\n"
             "HOST \"quoted\"\n");
  CHECK(config_host_names(home.dir.path()) ==
        std::vector<std::string>{"build-host", "lower", "other-host", "quoted"});
}

TEST_CASE("the host list reads Include files inside ~/.ssh only") {
  const SshHome home;
  const test::TempDir outside;
  write_config(outside.path() / "other", "Host outside-host\n");
  home.write("config", std::format("Include config.d/*\n"
                                   "Include ~/.ssh/extra {}\n"
                                   "Include ../.ssh-other\n"
                                   "Include /etc/ssh/ssh_config\n"
                                   "Host last\n",
                                   (outside.path() / "other").string()));
  home.write("config.d/b", "Host from-b\n");
  home.write("config.d/a", "Host from-a\nInclude nested\n");
  home.write("nested", "Host nested-host\n");
  home.write("extra", "Host extra-host\n");
  write_config(home.dir.path() / ".ssh-other", "Host sibling-host\n");
  CHECK(config_host_names(home.dir.path()) ==
        std::vector<std::string>{"from-a", "nested-host", "from-b", "extra-host", "last"});
}

TEST_CASE("Windows configured aliases skip comments and junctions in every include", "[windows]") {
  const SshHome home;
  const test::TempDir outside;
  write_config(outside.path() / "extra", "Host secret\n");
  home.write("config",
             "Host known # comment words\nInclude via/extra\nInclude via/*\n"
             "Include config.d/*\nHost other *.invalid !foo\n");
  home.write("config.d/named", "Host included\n");
  const auto made = test::run_command(std::format("mklink /J {} {}",
                                                  test::quoted(home.dir.path() / ".ssh" / "via"),
                                                  test::quoted(outside.path())));
  REQUIRE(made.exit_code == 0);
  CHECK(config_host_names(home.dir.path()) ==
        std::vector<std::string>{"known", "included", "other"});
}

TEST_CASE("the host list stops at 200 names and at 1 MiB") {
  const SshHome home;
  std::string many;
  for (int i = 0; i < 250; ++i) many += std::format("Host h{}\n", i);
  home.write("config", many);
  const auto names = config_host_names(home.dir.path());
  REQUIRE(names.size() == kMaxHostNames);
  CHECK(names.back() == "h199");

  const SshHome big;
  big.write("config", "Host first\nInclude large\nHost after\n");
  big.write("large", "Host large-host\n" + std::string(kMaxConfigBytes, '#'));
  CHECK(config_host_names(big.dir.path()) == std::vector<std::string>{"first", "after"});

  const SshHome none;
  CHECK(config_host_names(none.dir.path()).empty());
}

TEST_CASE("the host list skips a config file that others may change, as ssh does", "[posix]") {
  const SshHome home;
  home.write("config", "Host box\nInclude extra\nHost last\n");
  home.write("extra", "Host extra-host\n");
  const fs::path config = home.dir.path() / ".ssh" / "config";
  const fs::path extra = home.dir.path() / ".ssh" / "extra";
  CHECK(config_host_names(home.dir.path()) ==
        std::vector<std::string>{"box", "extra-host", "last"});

  test::set_file_mode(extra, 0664);
  CHECK(config_host_names(home.dir.path()) == std::vector<std::string>{"box", "last"});
  test::set_file_mode(extra, 0644);
  for (const unsigned mode : {0664U, 0646U, 0666U}) {
    INFO(std::format("{:o}", mode));
    test::set_file_mode(config, mode);
    CHECK(config_host_names(home.dir.path()).empty());
  }
  test::set_file_mode(config, 0600);
  CHECK(config_host_names(home.dir.path()).size() == 3);
}

TEST_CASE("the ssh call has each fixed option once and the host right after --") {
  const server::TunnelOptions options{
      .host = "build-host", .path = "~/work dir", .ssh = "ssh", .socket = "/run/x/h-1.sock"};
  const std::vector<std::string> args = server::ssh_arguments(options, 23456);
  CHECK(args.front() == "-T");
  for (const char* option :
       {"BatchMode=yes", "StrictHostKeyChecking=yes", "ConnectTimeout=10", "ServerAliveInterval=15",
        "ServerAliveCountMax=3", "ExitOnForwardFailure=yes", "ControlPath=none", "ForwardAgent=no",
        "ForwardX11=no", "PermitLocalCommand=no"}) {
    INFO(option);
    const auto at = std::ranges::find(args, option);
    REQUIRE(at != args.end());
    CHECK(*(at - 1) == "-o");
    CHECK(std::ranges::count(args, option) == 1);
  }
  const auto separator = std::ranges::find(args, "--");
  REQUIRE(separator + 2 == args.end() - 1);
  CHECK(*(separator + 1) == "build-host");
  const std::string& command = args.back();
  if constexpr (os::kFeatures.ssh_stream) {
    for (const char* option :
         {"ControlMaster=no", "ControlPersist=no", "ClearAllForwardings=yes", "UpdateHostKeys=no"})
      CHECK(std::ranges::count(args, option) == 1);
    CHECK(std::ranges::count(args, "-L") == 0);
    CHECK_THAT(command, ContainsSubstring("--exit-on-eof --ssh-stdio -- ~/'work dir'"));
    CHECK_FALSE(command.contains("--port"));
    CHECK_FALSE(command.contains("token"));
  } else {
    CHECK(std::ranges::count(args, "StreamLocalBindUnlink=yes") == 1);
    CHECK(*(separator - 2) == "-L");
    CHECK(*(separator - 1) == "/run/x/h-1.sock:127.0.0.1:23456");
    CHECK_THAT(command, ContainsSubstring("--exit-on-eof --port 23456 -- ~/'work dir'"));
  }
  CHECK_FALSE(command.contains("--allow-delete"));
  CHECK_FALSE(command.contains("--public-url"));

  server::TunnelOptions deleting = options;
  deleting.allow_delete = true;
  CHECK_THAT(server::ssh_arguments(deleting, 23456).back(),
             ContainsSubstring("--allow-delete --confirm-remote -- ~/'work dir'"));
}

TEST_CASE("the query for the host is built again from the decoded parameters") {
  using Params = std::vector<std::pair<std::string, std::string>>;
  CHECK(server::remote_target("node", Params{{"id", "4"}}) == "/api/v1/node?id=4");
  CHECK(server::remote_target("status", Params{}) == "/api/v1/status");
  CHECK(server::remote_target("resolve", Params{{"path", "/a b&c=d#e?/é"}}) ==
        "/api/v1/resolve?path=%2Fa%20b%26c%3Dd%23e%3F%2F%C3%A9");
  CHECK(server::remote_target("treemap", Params{{"label_w", "1"}, {"w", "2"}}) ==
        "/api/v1/treemap?label_w=1&w=2");
  CHECK_FALSE(server::remote_target("node", Params{{"Id", "4"}}));
  CHECK_FALSE(server::remote_target("node", Params{{"id2", "4"}}));
  CHECK_FALSE(server::remote_target("node", Params{{"", "4"}}));
  CHECK_FALSE(server::remote_target("node", Params{{"a-b", "4"}}));
  Params many(33, {"id", "1"});
  CHECK_FALSE(server::remote_target("node", many));
  many.resize(32);
  CHECK(server::remote_target("node", many));
  CHECK_FALSE(server::remote_target("search", Params{{"q", std::string(8 * 1024, 'x')}}));
  CHECK(server::remote_target("search", Params{{"q", std::string(8 * 1024 - 1, 'x')}}));
}

TEST_CASE("a JSON value is written again with its keys in order") {
  const std::string text =
      R"({"b":1,"a":[true,false,null,-3,1.5,"x\n",18446744073709551615],"c":{"d":{}}})";
  const auto value = parse_json(text);
  REQUIRE(value);
  JsonWriter writer(JsonWriter::Style::compact);
  write_json(writer, *value);
  CHECK(writer.text() == text);
}

TEST_CASE("the status of a ready host has remote and the local build") {
  const api::RemoteInfo remote{
      .host = "box", .path = "~", .state = "ready", .local_version = "maior 1.2"};
  const auto merged = api::host_status_body(
      R"({"state":"ready","root_path":"/home/u","build":"remote","remote":7,"n":2})", remote,
      "local");
  REQUIRE(merged);
  CHECK(*merged ==
        R"({"state":"ready","root_path":"/home/u","build":"local","n":2,"remote":{"host":"box",)"
        R"("path":"~","state":"ready","problem":null,"message":null,"local_version":"maior 1.2",)"
        R"("command":null}})");
  CHECK_FALSE(api::host_status_body("[1]", remote, "local"));
  CHECK_FALSE(api::host_status_body("<html>", remote, "local"));
  CHECK(api::remote_status_body(remote, "local") ==
        R"({"build":"local","remote":{"host":"box","path":"~","state":"ready","problem":null,)"
        R"("message":null,"local_version":"maior 1.2","command":null}})");
}

TEST_CASE("the URL line of the server gives its token, other lines nothing") {
  constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";
  const std::string origin = "http://127.0.0.1:23456";
  CHECK(server_url_token(std::format("{}/#token={}", origin, kToken), origin) == kToken);
  CHECK(server_url_token(std::format("{}/#token={}\r", origin, kToken), origin) == kToken);
  CHECK_FALSE(server_url_token(std::format("http://127.0.0.1:1/#token={}", kToken), origin));
  CHECK_FALSE(server_url_token(std::format("{}/#token=short", origin), origin));
  CHECK_FALSE(server_url_token(std::format("{}/#token={};x", origin, kToken), origin));
  CHECK_FALSE(server_url_token("maior: serving /x", origin));
  CHECK_FALSE(server_url_token(std::format("{}/?token={}", origin, kToken), origin));
  CHECK_FALSE(terminal_text(std::format("{}/?token={}", origin, kToken)).contains(kToken));
  CHECK_FALSE(terminal_text(std::format("again: {}/#token={}", origin, kToken)).contains(kToken));
}

}  // namespace
}  // namespace maior::ssh
