#include "cli/args.h"

#include <catch2/catch_test_macros.hpp>
#include <vector>

namespace maior::cli {
namespace {

std::expected<Command, ArgsError> parse(std::vector<std::string_view> args) {
  return parse_command_line(args);
}

ScanArgs parse_scan(std::vector<std::string_view> args) {
  const auto command = parse(std::move(args));
  REQUIRE(command);
  REQUIRE(std::holds_alternative<ScanArgs>(*command));
  return std::get<ScanArgs>(*command);
}

std::string error_of(std::vector<std::string_view> args) {
  const auto command = parse(std::move(args));
  REQUIRE_FALSE(command);
  return command.error().message;
}

TEST_CASE("a path alone gives the defaults") {
  const ScanArgs args = parse_scan({"scan", "/tmp"});
  CHECK(args.path == "/tmp");
  CHECK_FALSE(args.json);
  CHECK_FALSE(args.threads);
  CHECK_FALSE(args.files);
}

TEST_CASE("options come before or after the path") {
  const ScanArgs args = parse_scan({"scan", "--json", "/tmp", "--threads", "3", "--files=10"});
  CHECK(args.path == "/tmp");
  CHECK(args.json);
  CHECK(args.threads == 3);
  CHECK(args.files == 10);
}

TEST_CASE("reader choice is explicit and limited to local scans") {
  CHECK_FALSE(parse_scan({"scan", "."}).reader);
  CHECK(parse_scan({"scan", "--reader", "walk", "."}).reader == ScanReader::walk);
  CHECK(parse_scan({"scan", "--reader=mft", "."}).reader == ScanReader::mft);
  const auto ordinary = parse({"serve", "C:/"});
  REQUIRE(ordinary);
  CHECK_FALSE(std::get<ServeArgs>(*ordinary).reader);
  for (const auto& args :
       {std::vector<std::string_view>{"serve", "--reader", "mft", "C:/"},
        std::vector<std::string_view>{"serve", "--desktop", "--reader", "mft", "--", "C:/"}}) {
    const auto launch = parse(args);
    REQUIRE(launch);
    CHECK(std::get<ServeArgs>(*launch).reader == ScanReader::mft);
    CHECK_FALSE(std::get<ServeArgs>(*launch).allow_delete);
  }
  CHECK_FALSE(parse({"scan", "--reader", "bad", "."}));
  CHECK_FALSE(parse({"scan", "--reader=mft", "--reader=walk", "."}));
  CHECK_FALSE(parse({"scan", "--reader=mft", "--cross", "other", "."}));
  CHECK_FALSE(parse({"serve", "--reader=mft", "--background", "."}));
  CHECK_FALSE(parse({"serve", "--reader=mft", "--from-runner", "."}));
  CHECK_FALSE(parse({"serve", "--reader=mft", "--exit-on-eof", "--no-open", "."}));
  CHECK_FALSE(parse({"ssh", "--reader=mft", "server"}));
}

TEST_CASE("diagnostics are local to scan and lifting the time limit needs explicit MFT") {
  const auto ordinary = parse_scan({"scan", "--json", "."});
  CHECK_FALSE(ordinary.diagnostics);
  CHECK_FALSE(ordinary.no_mft_timeout);
  const auto walk = parse_scan({"scan", ".", "--diagnostics", "--json"});
  CHECK(walk.diagnostics);
  CHECK(walk.json);
  CHECK_FALSE(walk.no_mft_timeout);
  const auto fast = parse_scan({"scan", "--no-mft-timeout", "--reader", "mft", "--diagnostics",
                                "--files", "1", "--", "C:/"});
  CHECK(fast.reader == ScanReader::mft);
  CHECK(fast.files == 1);
  CHECK(fast.diagnostics);
  CHECK(fast.no_mft_timeout);
  CHECK_FALSE(parse({"scan", ".", "--no-mft-timeout"}));
  CHECK_FALSE(parse({"scan", ".", "--no-mft-timeout", "--reader=mft"}));
  CHECK_FALSE(parse({"scan", ".", "--no-mft-timeout", "--diagnostics"}));
  CHECK_FALSE(parse({"scan", ".", "--no-mft-timeout", "--diagnostics", "--reader=walk"}));
  CHECK_FALSE(parse({"scan", ".", "--diagnostics", "--diagnostics"}));
  CHECK_FALSE(parse({"scan", ".", "--diagnostics=yes"}));
  CHECK_FALSE(parse({"scan", ".", "--reader=mft", "--diagnostics", "--no-mft-timeout=1"}));
  CHECK_FALSE(parse(
      {"scan", ".", "--reader=mft", "--diagnostics", "--no-mft-timeout", "--no-mft-timeout"}));
  for (const auto* option : {"--diagnostics", "--no-mft-timeout"}) {
    CHECK_FALSE(parse({"serve", "--reader=mft", option, "."}));
    CHECK_FALSE(parse({"ssh", option, "host"}));
    CHECK(parse_scan({"scan", "--", option}).path == option);
  }
}

TEST_CASE("a path that starts with a dash follows --") {
  CHECK(parse_scan({"scan", "--", "-odd"}).path == "-odd");
  CHECK(parse_scan({"scan", "--json", "--", "--threads=2"}).path == "--threads=2");
  const auto serve = parse({"serve", "--no-open", "--", "-odd"});
  REQUIRE(serve);
  CHECK(std::get<ServeArgs>(*serve).path == "-odd");
}

TEST_CASE("bad command lines are rejected") {
  CHECK(error_of({}) == "missing command");
  CHECK(error_of({"list"}) == "unknown command 'list'");
  CHECK(error_of({"scan"}) == "missing <PATH>");
  CHECK(error_of({"scan", "a", "b"}) == "unexpected argument 'b'");
  CHECK(error_of({"scan", "a", "--fast"}) == "unknown option '--fast'");
  CHECK(error_of({"scan", "a", "--threads"}) == "'--threads' needs a value");
  CHECK(error_of({"scan", "a", "--threads", "-1"}) == "invalid value '-1' for '--threads'");
  CHECK(error_of({"scan", "a", "--files=2x"}) == "invalid value '2x' for '--files'");
  CHECK(error_of({"scan", "a", "--json=yes"}) == "'--json' takes no value");
  CHECK(error_of({"scan", "a", "--files", "1", "--files", "2"}) ==
        "'--files' cannot be used more than once");
}

TEST_CASE("help and version are messages") {
  for (const auto& args : {std::vector<std::string_view>{"--help"},
                           {"-V"},
                           {"scan", "-h"},
                           {"help"},
                           {"help", "scan"},
                           {"help", "serve"}}) {
    const auto command = parse(args);
    REQUIRE(command);
    CHECK(std::holds_alternative<Message>(*command));
  }
}

TEST_CASE("version prints the version of the build") {
  const auto command = parse({"--version"});
  REQUIRE(command);
  REQUIRE(std::holds_alternative<Message>(*command));
  CHECK(std::get<Message>(*command).text == "maior " MAIOR_VERSION "\n");
}

TEST_CASE("help names the usage of its command") {
  const auto scan = parse({"help", "scan"});
  const auto serve = parse({"help", "serve"});
  REQUIRE((scan && serve));
  CHECK(std::get<Message>(*scan).text == std::get<Message>(*parse({"scan", "--help"})).text);
  CHECK(std::get<Message>(*serve).text == std::get<Message>(*parse({"serve", "-h"})).text);
  CHECK(std::get<Message>(*parse({"help"})).text == std::get<Message>(*parse({"-h"})).text);
  CHECK(error_of({"help", "list"}) == "unknown command 'list'");
  CHECK(error_of({"help", "scan", "serve"}) == "unexpected argument 'serve'");
}

TEST_CASE("ssh takes a host, a path and the options of both ends") {
  const auto plain = parse({"ssh", "box"});
  REQUIRE(plain);
  const auto& ssh = std::get<SshArgs>(*plain);
  CHECK(ssh.host == "box");
  CHECK_FALSE(ssh.path);
  CHECK(ssh.open);

  const auto full = parse({"ssh", "--no-open", "box", "/srv", "--port", "4100", "--public-url",
                           "http://remote.localhost:1355", "--threads=6", "--token-file",
                           "~/.local/state/maior/token"});
  REQUIRE(full);
  const auto& all = std::get<SshArgs>(*full);
  CHECK(all.path == "/srv");
  CHECK_FALSE(all.open);
  CHECK(all.port == 4100);
  CHECK(all.public_origin->origin == "http://remote.localhost:1355");
  CHECK(all.threads == 6);
  CHECK(all.token_file == "~/.local/state/maior/token");

  CHECK(error_of({"ssh"}) == "missing <HOST>");
  CHECK(error_of({"ssh", "box", "/a", "/b"}) == "unexpected argument '/b'");
  CHECK(error_of({"ssh", "-oProxyCommand=x", "box"}) == "unexpected argument '-oProxyCommand=x'");
  CHECK(error_of({"ssh", "--", "-oProxyCommand=x"}) == "invalid host '-oProxyCommand=x'");
  CHECK_FALSE(ssh.allow_delete);
  const auto deleting = parse({"ssh", "box", "--allow-delete"});
  REQUIRE(deleting);
  CHECK(std::get<SshArgs>(*deleting).allow_delete);
  CHECK(error_of({"ssh", "box", "--allow-delete=1"}) == "'--allow-delete' takes no value");
  CHECK(error_of({"ssh", "box", "--allow-delete", "--allow-delete"}) ==
        "'--allow-delete' cannot be used more than once");
  CHECK(error_of({"ssh", "box", "--confirm-remote"}) == "unexpected argument '--confirm-remote'");
  CHECK(std::get<ServeArgs>(*parse({"serve", "/a", "--exit-on-eof"})).exit_on_eof);
}

TEST_CASE("the SSH stream has no listener, session registration or independent dialog") {
  const auto read = parse({"serve", "/a", "--ssh-stdio", "--exit-on-eof", "--no-open"});
  REQUIRE(read);
  CHECK(std::get<ServeArgs>(*read).ssh_stdio);
  const auto writing = parse({"serve", "/a", "--ssh-stdio", "--exit-on-eof", "--no-open",
                              "--allow-delete", "--confirm-remote"});
  REQUIRE(writing);
  CHECK(std::get<ServeArgs>(*writing).confirm_remote);
  CHECK_FALSE(parse({"serve", "/a", "--ssh-stdio", "--no-open"}));
  CHECK_FALSE(parse({"serve", "/a", "--ssh-stdio", "--exit-on-eof"}));
  for (const auto& option : {"--token-file=/private", "--port=14567", "--allow-delete",
                             "--confirm-remote", "--desktop", "--background", "--standalone",
                             "--from-runner", "--public-url=http://example.org", "--cross=/data"})
    CHECK_FALSE(parse({"serve", "/a", "--ssh-stdio", "--exit-on-eof", "--no-open", option}));
}

TEST_CASE("scan, serve and ssh take --cross more than once") {
  const ScanArgs scan = parse_scan({"scan", "/r", "--cross", "work", "--cross=/r/b c"});
  CHECK(scan.cross == std::vector<std::string>{"work", "/r/b c"});
  CHECK(parse_scan({"scan", "/r"}).cross.empty());
  const auto serve = parse({"serve", "--cross", "/r/x", "/r", "--cross", "y"});
  REQUIRE(serve);
  CHECK(std::get<ServeArgs>(*serve).cross == std::vector<std::string>{"/r/x", "y"});
  const auto ssh = parse({"ssh", "box", "--cross", "~/work", "--cross", "data"});
  REQUIRE(ssh);
  CHECK(std::get<SshArgs>(*ssh).cross == std::vector<std::string>{"~/work", "data"});
  CHECK(error_of({"scan", "/r", "--cross"}) == "'--cross' needs a directory");
  CHECK(error_of({"serve", "/r", "--cross="}) == "'--cross' needs a directory");
  CHECK(error_of({"ssh", "box", "--cross"}) == "'--cross' needs a directory");
}

TEST_CASE("shared map options report errors with the usage of their command") {
  for (const auto* command : {"serve", "ssh"}) {
    const auto help = parse({command, "--help"});
    REQUIRE(help);
    const auto duplicate = parse({command, "target", "--threads=3", "--threads", "4"});
    REQUIRE_FALSE(duplicate);
    CHECK(duplicate.error().usage == std::get<Message>(*help).text);
    CHECK(duplicate.error().message == "'--threads' cannot be used more than once");
    CHECK(error_of({command, "target", "--port=0"}) == "'--port' needs a number from 1 to 65535");
    CHECK(error_of({command, "target", "--token-file="}) == "'--token-file' needs a file");
    CHECK(error_of({command, "target", "--no-open=1"}) == "'--no-open' takes no value");
  }
}

TEST_CASE("local map flags stay local and each command validates its own arguments") {
  for (const auto* flag : {"--desktop", "--background", "--standalone", "--from-runner",
                           "--no-cache", "--ssh-stdio", "--exit-on-eof", "--confirm-remote"}) {
    CHECK(error_of({"ssh", "box", flag}) == std::string("unexpected argument '") + flag + "'");
  }
  CHECK(error_of({"serve", "/a", "/b", "--help"}) == "unexpected argument '/b'");
  const auto help = parse({"ssh", "box", "/a", "/b", "--help"});
  REQUIRE(help);
  CHECK(std::holds_alternative<Message>(*help));
}

TEST_CASE("serve takes a path and its options") {
  const auto plain = parse({"serve", "/tmp"});
  REQUIRE(plain);
  const auto& serve = std::get<ServeArgs>(*plain);
  CHECK(serve.path == "/tmp");
  CHECK(serve.open);
  CHECK_FALSE(serve.threads);

  const auto full = parse({"serve", "--no-open", "/tmp", "--threads=4"});
  REQUIRE(full);
  CHECK_FALSE(std::get<ServeArgs>(*full).open);
  CHECK(std::get<ServeArgs>(*full).threads == 4);
  CHECK_FALSE(serve.port);
  CHECK_FALSE(serve.public_origin);
  CHECK_FALSE(serve.token_file);

  const auto proxied = parse({"serve", "/tmp", "--port", "41000", "--public-url",
                              "http://Maior.localhost:1355/", "--token-file=/tmp/t"});
  REQUIRE(proxied);
  const auto& behind = std::get<ServeArgs>(*proxied);
  CHECK(behind.port == 41000);
  REQUIRE(behind.public_origin);
  CHECK(behind.public_origin->origin == "http://maior.localhost:1355");
  CHECK(behind.token_file == "/tmp/t");
  CHECK_FALSE(behind.allow_delete);

  CHECK_FALSE(serve.no_cache);
  const auto uncached = parse({"serve", "/tmp", "--no-cache"});
  REQUIRE(uncached);
  CHECK(std::get<ServeArgs>(*uncached).no_cache);
  CHECK(error_of({"serve", "/a", "--no-cache=yes"}) == "'--no-cache' takes no value");
  CHECK_FALSE(serve.from_runner);
  const auto runner = parse({"serve", "/tmp", "--from-runner"});
  REQUIRE(runner);
  CHECK(std::get<ServeArgs>(*runner).from_runner);
  CHECK(error_of({"serve", "/a", "--from-runner=1"}) == "'--from-runner' takes no value");

  const auto deleting = parse({"serve", "/tmp", "--allow-delete"});
  REQUIRE(deleting);
  CHECK(std::get<ServeArgs>(*deleting).allow_delete);
  CHECK(error_of({"serve", "/a", "--allow-delete=yes"}) == "'--allow-delete' takes no value");

  CHECK_FALSE(std::get<ServeArgs>(*deleting).confirm_remote);
  const auto remote =
      parse({"serve", "/tmp", "--allow-delete", "--confirm-remote", "--exit-on-eof", "--no-open"});
  REQUIRE(remote);
  CHECK(std::get<ServeArgs>(*remote).confirm_remote);
  const std::string needs =
      "'--confirm-remote' needs '--allow-delete', '--exit-on-eof' and '--no-open'";
  CHECK(error_of({"serve", "/a", "--confirm-remote", "--exit-on-eof", "--no-open"}) == needs);
  CHECK(error_of({"serve", "/a", "--allow-delete", "--confirm-remote", "--no-open"}) == needs);
  CHECK(error_of({"serve", "/a", "--allow-delete", "--confirm-remote", "--exit-on-eof"}) == needs);
  CHECK(error_of({"serve", "/a", "--allow-delete", "--confirm-remote=1"}) ==
        "'--confirm-remote' takes no value");

  CHECK(error_of({"serve"}) == "missing <PATH>");
  CHECK(error_of({"serve", "/a", "/b"}) == "unexpected argument '/b'");
  CHECK(error_of({"serve", "/a", "--bind", "8"}) == "unexpected argument '--bind'");
  CHECK(error_of({"serve", "/a", "--port", "1", "--port=2"}) ==
        "'--port' cannot be used more than once");
  CHECK(error_of({"serve", "--no-open", "/a", "--no-open"}) ==
        "'--no-open' cannot be used more than once");
  for (const std::string_view port : {"0", "65536", "x", ""}) {
    CHECK(error_of({"serve", "/a", "--port", port}) == "'--port' needs a number from 1 to 65535");
  }
  CHECK(error_of({"serve", "/a", "--port"}) == "'--port' needs a number from 1 to 65535");
  CHECK(error_of({"serve", "/a", "--public-url", "maior.localhost:1355"}) ==
        "invalid URL 'maior.localhost:1355' for '--public-url'; use http://<host>[:<port>]");
  CHECK(error_of({"serve", "/a", "--public-url", "http://a.localhost/x"}) ==
        "invalid URL 'http://a.localhost/x' for '--public-url'; use http://<host>[:<port>]");
  CHECK(error_of({"serve", "/a", "--public-url"}) == "'--public-url' needs a value");
  CHECK(error_of({"serve", "/a", "--token-file"}) == "'--token-file' needs a file");
  CHECK(error_of({"serve", "/a", "--token-file="}) == "'--token-file' needs a file");
  CHECK(error_of({"serve", "/a", "--threads", "x"}) == "'--threads' needs a number");
  CHECK(error_of({"serve", "/a", "--no-open=1"}) == "'--no-open' takes no value");
  CHECK(std::holds_alternative<Message>(*parse({"serve", "--help"})));
}

}  // namespace
}  // namespace maior::cli
