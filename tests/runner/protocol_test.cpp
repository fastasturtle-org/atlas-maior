#include "runner/protocol.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

namespace maior::runner {
namespace {

using Catch::Matchers::ContainsSubstring;

std::string error_of(std::string_view text) {
  const auto request = parse_request(text);
  REQUIRE_FALSE(request);
  return request.error();
}

TEST_CASE("a request of each op is read") {
  CHECK(std::holds_alternative<ProbeRequest>(parse_request(R"({"op":"probe"})").value()));

  const auto scan =
      std::get<ScanRequest>(parse_request(R"({"op":"scan","path":"/x","files":3})").value());
  CHECK(scan.path == "/x");
  CHECK(scan.files == 3);
  CHECK_FALSE(scan.threads);

  const auto bench = std::get<BenchRequest>(
      parse_request(R"({"op":"bench","path":"/x","runs":2,"tool":"maior-files"})").value());
  CHECK(bench.runs == 2);
  CHECK_FALSE(bench.cold);
  CHECK(bench.tool == "maior-files");

  const auto defaults = std::get<BenchRequest>(
      parse_request(R"({"op":"bench","path":"/x","tool":null,"threads":null})").value());
  CHECK(defaults.runs == 5);
  CHECK_FALSE(defaults.tool);

  const auto serve = std::get<ServeRequest>(
      parse_request(R"({"op":"serve","path":"/x","client_pid":321,"threads":4})").value());
  CHECK(serve.path == "/x");
  CHECK(serve.client_pid == 321);
  CHECK(serve.threads == 4);
}

TEST_CASE("a serve request needs a client and names no program") {
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x"})"),
             ContainsSubstring("`client_pid` must be a process id"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":0})"),
             ContainsSubstring("`client_pid` must be a process id"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":4294967296})"),
             ContainsSubstring("`client_pid` must be a process id"));
  CHECK_THAT(error_of(R"({"op":"serve","client_pid":5})"),
             ContainsSubstring("missing field `path`"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"program":"/bin/sh"})"),
             ContainsSubstring("unknown field `program`"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"token_file":"/x/t"})"),
             ContainsSubstring("unknown field `token_file`"));
}

TEST_CASE("a serve request may carry a port, a public URL and a token") {
  const auto serve = std::get<ServeRequest>(
      parse_request(R"({"op":"serve","path":"/x","client_pid":5,"port":41000,)"
                    R"("public_url":"http://maior.localhost:1355","token":"abc"})")
          .value());
  CHECK(serve.port == 41000);
  CHECK(serve.public_url == "http://maior.localhost:1355");
  CHECK(serve.token == "abc");

  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"port":0})"),
             ContainsSubstring("`port` must be from 1 to 65535"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"port":65536})"),
             ContainsSubstring("`port` must be from 1 to 65535"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"public_url":"a.localhost"})"),
             ContainsSubstring("`public_url` must be http://<host>[:<port>]"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"public_url":5})"),
             ContainsSubstring("`public_url` must be a string"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"token":""})"),
             ContainsSubstring("`token` must not be empty"));
}

TEST_CASE("the runner forwards a cache opt-out only for serve") {
  const Request request = ServeRequest{.path = "/s", .client_pid = 77, .no_cache = true};
  CHECK(std::get<ServeRequest>(parse_request(request_json(request)).value()).no_cache);
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"no_cache":1})"),
             ContainsSubstring("`no_cache` must be true or false"));
  CHECK_THAT(error_of(R"({"op":"scan","path":"/x","no_cache":true})"),
             ContainsSubstring("unknown field `no_cache`"));
}

TEST_CASE("a serve request may allow delete") {
  const auto plain =
      std::get<ServeRequest>(parse_request(R"({"op":"serve","path":"/x","client_pid":5})").value());
  CHECK_FALSE(plain.allow_delete);
  const auto allowed = std::get<ServeRequest>(
      parse_request(R"({"op":"serve","path":"/x","client_pid":5,"allow_delete":true})").value());
  CHECK(allowed.allow_delete);
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"allow_delete":"yes"})"),
             ContainsSubstring("`allow_delete` must be true or false"));
  CHECK_THAT(error_of(R"({"op":"scan","path":"/x","allow_delete":true})"),
             ContainsSubstring("unknown field `allow_delete`"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"confirm":true})"),
             ContainsSubstring("unknown field `confirm`"));
}

TEST_CASE("an unknown op is rejected") {
  CHECK_THAT(error_of(R"({"op":"exec"})"),
             ContainsSubstring("invalid request: unknown operation `exec`"));
  CHECK_THAT(error_of(R"({"path":"/x"})"), ContainsSubstring("missing field `op`"));
  CHECK_THAT(error_of(R"({"op":["scan"]})"), ContainsSubstring("`op` must be a string"));
  CHECK_THAT(error_of(R"(["probe"])"), ContainsSubstring("must be a JSON object"));
}

TEST_CASE("an unknown field is rejected") {
  CHECK_THAT(error_of(R"({"op":"probe","command":"/bin/sh"})"),
             ContainsSubstring("unknown field `command`"));
  CHECK_THAT(error_of(R"({"op":"scan","path":"/x","exec":"rm"})"),
             ContainsSubstring("unknown field `exec`"));
  CHECK_THAT(error_of(R"({"op":"scan","path":"/x","runs":1})"),
             ContainsSubstring("unknown field `runs`"));
}

TEST_CASE("a tool path instead of a tool name is rejected") {
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","tool":"/bin/sh"})"),
             ContainsSubstring("unknown tool /bin/sh; the tools are: maior, maior-files, "
                               "du, gdu, dua, pdu"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","tool":"/usr/bin/du"})"),
             ContainsSubstring("unknown tool /usr/bin/du"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","tool_path":"/opt/x/du"})"),
             ContainsSubstring("unknown field `tool_path`"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","command":["du","-sk"]})"),
             ContainsSubstring("unknown field `command`"));
}

TEST_CASE("values are checked") {
  CHECK_THAT(error_of(R"({"op":"scan","path":"rel/dir"})"),
             ContainsSubstring("the path must be absolute: rel/dir"));
  CHECK_THAT(error_of(R"({"op":"scan"})"), ContainsSubstring("missing field `path`"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","runs":0})"),
             ContainsSubstring("runs must be at least 1"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","runs":-1})"),
             ContainsSubstring("`runs` must be a whole number"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","runs":1.5})"),
             ContainsSubstring("`runs` must be a whole number"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","cold":"yes"})"),
             ContainsSubstring("`cold` must be true or false"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","cold":true})"),
             ContainsSubstring("a cold benchmark needs a tool"));
  CHECK(parse_request(R"({"op":"bench","path":"/x","cold":true,"tool":"du"})"));
  CHECK_THAT(error_of(R"({"op":"scan","path":"/x","cross":"/x/a"})"),
             ContainsSubstring("`cross` must be a list of paths"));
  CHECK_THAT(error_of(R"({"op":"scan","path":"/x","cross":["rel"]})"),
             ContainsSubstring("`cross` must be a list of absolute paths"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"cross":[1]})"),
             ContainsSubstring("`cross` must be a list of absolute paths"));
  CHECK_THAT(error_of(R"({"op":"serve","path":"/x","client_pid":5,"cross":["/x/a\u0000b"]})"),
             ContainsSubstring("`cross` must be a list of absolute paths"));
  CHECK_THAT(error_of(R"({"op":"bench","path":"/x","cross":["/x/a"]})"),
             ContainsSubstring("unknown field `cross`"));
  std::string many = R"({"op":"scan","path":"/x","cross":[)";
  for (std::size_t i = 0; i <= kMaxCross; ++i) many += std::format(R"({}"/x/{}")", i ? "," : "", i);
  CHECK_THAT(error_of(many + "]}"), ContainsSubstring("at most 64 paths"));
  CHECK_THAT(error_of(R"({"op":"probe","op":"scan"})"), ContainsSubstring("duplicate key"));
  CHECK_THAT(error_of(R"({"op":"probe"} {"op":"scan"})"), ContainsSubstring("trailing data"));
}

TEST_CASE("a request survives the trip through JSON") {
  const Request scan = ScanRequest{.path = "/a b", .files = 2, .threads = std::nullopt};
  const auto back = std::get<ScanRequest>(parse_request(request_json(scan)).value());
  CHECK(back.path == "/a b");
  CHECK(back.files == 2);
  CHECK_FALSE(back.threads);

  const Request bench =
      BenchRequest{.path = "/x", .runs = 3, .cold = true, .tool = "du", .threads = 4};
  const auto bench_back = std::get<BenchRequest>(parse_request(request_json(bench)).value());
  CHECK(bench_back.runs == 3);
  CHECK(bench_back.cold);
  CHECK(bench_back.tool == "du");
  CHECK(bench_back.threads == 4);

  const Request serve = ServeRequest{.path = "/s", .client_pid = 77, .threads = std::nullopt};
  const auto serve_back = std::get<ServeRequest>(parse_request(request_json(serve)).value());
  CHECK(serve_back.path == "/s");
  CHECK(serve_back.client_pid == 77);
  CHECK_FALSE(serve_back.threads);
  CHECK_FALSE(serve_back.port);
  CHECK_FALSE(serve_back.public_url);
  CHECK_FALSE(serve_back.token);

  const Request full = ServeRequest{.path = "/s",
                                    .client_pid = 77,
                                    .port = 41000,
                                    .public_url = "http://maior.localhost:1355",
                                    .token = "t0ken"};
  const auto full_back = std::get<ServeRequest>(parse_request(request_json(full)).value());
  CHECK(full_back.port == 41000);
  CHECK(full_back.public_url == "http://maior.localhost:1355");
  CHECK(full_back.token == "t0ken");
  CHECK_FALSE(full_back.allow_delete);
  CHECK_FALSE(full_back.no_cache);
  CHECK(request_json(full).find("no_cache") == std::string::npos);
  CHECK(request_json(full).find("allow_delete") == std::string::npos);

  const Request deleting = ServeRequest{.path = "/s", .client_pid = 77, .allow_delete = true};
  CHECK(std::get<ServeRequest>(parse_request(request_json(deleting)).value()).allow_delete);
  CHECK(request_json(deleting).find("cross") == std::string::npos);

  const Request crossing_scan = ScanRequest{.path = "/s", .cross = {"/s/a", "/s/b c"}};
  CHECK(std::get<ScanRequest>(parse_request(request_json(crossing_scan)).value()).cross ==
        std::vector<std::filesystem::path>{"/s/a", "/s/b c"});
  const Request crossing_serve = ServeRequest{.path = "/s", .client_pid = 77, .cross = {"/s/a"}};
  CHECK(std::get<ServeRequest>(parse_request(request_json(crossing_serve)).value()).cross ==
        std::vector<std::filesystem::path>{"/s/a"});
}

TEST_CASE("a response survives the trip through JSON") {
  Response response{
      .ok = false,
      .op = "bench",
      .error = "no \"luck\"",
      .full_disk_access = false,
      .access = Access{.protected_dir = "/p", .runner_can_list = false, .child_du_can_read = true},
      .runner_version = "0.1.0",
      .runner_commit = "abc",
      .scan = std::nullopt,
      .bench = BenchResult{.report_stem = "2026-12-08-120000", .report_file = "/s/output.txt"},
  };
  const std::string json = response_json(response);
  CHECK_THAT(json, ContainsSubstring("\"op\": \"bench\""));
  const auto back = parse_response(json);
  REQUIRE(back);
  CHECK(response_json(*back) == json);

  const auto bare =
      parse_response(R"({"ok":false,"op":null,"error":"bad","full_disk_access":null,"access":null,)"
                     R"("runner_version":"v","runner_commit":"c"})");
  REQUIRE(bare);
  CHECK_FALSE(bare->op);
  CHECK_FALSE(bare->full_disk_access);
  CHECK(bare->error == "bad");
  CHECK_FALSE(parse_response(R"({"ok":true})"));

  Response served{.ok = true, .op = "serve", .runner_version = "v", .runner_commit = "c"};
  served.serve = ServeResult{.url = "http://127.0.0.1:5/#token=ab", .pid = 99};
  const auto served_back = parse_response(response_json(served));
  REQUIRE(served_back);
  REQUIRE(served_back->serve);
  CHECK(served_back->serve->url == "http://127.0.0.1:5/#token=ab");
  CHECK(served_back->serve->pid == 99);
  CHECK_FALSE(parse_response(R"({"ok":true,"runner_version":"v","runner_commit":"c",)"
                             R"("serve":{"url":"u","pid":0}})"));
}

}  // namespace
}  // namespace maior::runner
