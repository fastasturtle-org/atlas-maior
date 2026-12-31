#include "api/api.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

#include "api/file_groups.h"
#include "api/status_body.h"
#include "support/json_body.h"
#include "support/sample_tree.h"
#include "tree/builder.h"
#include "util/json_value.h"

namespace maior::api {
namespace {

using Catch::Matchers::ContainsSubstring;
using tree::kRoot;

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

class FakeBackend final : public Backend {
 public:
  [[nodiscard]] Status status() const override { return current; }
  [[nodiscard]] std::shared_ptr<const ReadyScan> ready() const override { return current.ready; }
  RescanStart start_rescan() override {
    if (deleting) return RescanStart::delete_running;
    if (current.state == ScanState::scanning) return RescanStart::scan_running;
    current.state = ScanState::scanning;
    return RescanStart::started;
  }
  MountStart start_mount(std::uint64_t scan, tree::NodeRef node) override {
    mounts.emplace_back(scan, node.value());
    return mount_start;
  }
  bool cancel_scan() override {
    if (current.state != ScanState::scanning) return false;
    current.state = current.ready ? ScanState::ready : ScanState::cancelled;
    current.cancelled = true;
    return true;
  }
  bool reveal(const std::string& path) override {
    revealed.push_back(path);
    return true;
  }
  [[nodiscard]] bool reveal_enabled() const override { return current.reveal_enabled; }
  [[nodiscard]] bool delete_enabled() const override { return current.delete_enabled; }
  [[nodiscard]] bool can_review_owner(const ReadyScan&, tree::NodeRef) const override {
    return offer_review;
  }
  [[nodiscard]] std::optional<std::string> protection(std::string_view path) const override {
    if (path == "/r") return "the scanned folder";
    if (offer_review && path == "/r/a" && !protected_paths.empty()) {
      return "a folder owned by another user or group";
    }
    if (std::ranges::find(protected_paths, path) != protected_paths.end()) return "a system folder";
    return std::nullopt;
  }
  std::expected<void, DeleteRefusal> start_delete(std::uint64_t scan_id, tree::NodeRef node,
                                                  std::uint64_t attempt) override {
    deletes.emplace_back(scan_id, node.value());
    if (refusal) return std::unexpected(*refusal);
    progress.attempt = attempt;
    return {};
  }
  [[nodiscard]] DeleteProgress delete_progress() const override { return progress; }
  [[nodiscard]] std::expected<FolderMap, FolderRefusal> scan_folder(std::int64_t, double,
                                                                    double) const override {
    return std::unexpected(folder_refusal);
  }

  void make_ready(std::uint64_t id, tree::Tree tree) {
    current.state = ScanState::ready;
    current.ready = std::make_shared<const ReadyScan>(ReadyScan{
        .id = id,
        .tree = std::make_shared<const tree::Tree>(std::move(tree)),
        .stats = {.files = 4,
                  .dirs = 3,
                  .allocated = 1450,
                  .logical = 391,
                  .errors = 2,
                  .elapsed_ms = 120,
                  .finished_unix_ms = 1700000000000},
    });
  }

  Status current{.state = ScanState::scanning, .root_path = "/r"};
  std::vector<std::string> revealed;
  std::vector<std::string> protected_paths;
  bool offer_review = false;
  bool deleting = false;
  std::optional<DeleteRefusal> refusal;
  std::vector<std::pair<std::uint64_t, std::uint32_t>> deletes;
  std::vector<std::pair<std::uint64_t, std::uint32_t>> mounts;
  MountStart mount_start = MountStart::started;
  DeleteProgress progress;
  FolderRefusal folder_refusal = FolderRefusal::no_map;
};

constexpr std::array kAssets{
    Asset{"index.html", "<!doctype html><title>t</title>"},
    Asset{"assets/app.js", "console.log(1)"},
    // The head of an ICO file and of a PNG file: the bytes hold zeros.
    Asset{"favicon.ico", std::string_view("\0\0\1\0\3\0", 6)},
    Asset{"favicon-32.png", std::string_view("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)},
};

struct ApiEnv {
  explicit ApiEnv(std::optional<WebOrigin> public_origin = std::nullopt)
      : api(backend,
            AccessRules{
                .token = std::string(kToken), .port = kPort, .public_origin = public_origin},
            kAssets, nullptr, "local-map") {}

  [[nodiscard]] Response call(std::string method, std::string path,
                              std::vector<std::pair<std::string, std::string>> params = {}) const {
    Request request{
        .method = std::move(method),
        .path = std::move(path),
        .params = std::move(params),
        .host = std::format("127.0.0.1:{}", kPort),
        .token = std::string(kToken),
    };
    return api.handle(request);
  }
  [[nodiscard]] Response get(std::string path,
                             std::vector<std::pair<std::string, std::string>> params = {}) const {
    return call("GET", std::move(path), std::move(params));
  }

  FakeBackend backend;
  Api api;
};

using test::error_code;
using test::json;

TEST_CASE("the token is 64 hex digits and new each time") {
  const std::string a = make_token();
  CHECK(a.size() == 64);
  CHECK(a.find_first_not_of("0123456789abcdef") == std::string::npos);
  CHECK(make_token() != a);
  CHECK(same_token("abc", "abc"));
  CHECK_FALSE(same_token("abc", "abd"));
  CHECK_FALSE(same_token("abc", "abcd"));
  CHECK_FALSE(same_token("", ""));
}

TEST_CASE("the API needs the token") {
  ApiEnv env;
  Request request{
      .method = "GET", .path = "/api/v1/status", .host = std::format("127.0.0.1:{}", kPort)};
  CHECK(env.api.handle(request).status == 403);
  request.token = "0123456789abcdef0123456789abcdee";
  CHECK(env.api.handle(request).status == 403);
  CHECK(error_code(env.api.handle(request)) == "forbidden");
  request.token = std::string(kToken);
  CHECK(env.api.handle(request).status == 200);
}

TEST_CASE("Host must be the server itself") {
  ApiEnv env;
  Request request{.method = "GET", .path = "/api/v1/status", .token = std::string(kToken)};
  CHECK(env.api.handle(request).status == 403);
  for (const std::string host : {"evil.example:4321", "127.0.0.1:4322", "127.0.0.1", "localhost",
                                 "127.0.0.1:4321.evil.example"}) {
    request.host = host;
    CHECK(env.api.handle(request).status == 403);
  }
  request.host = "localhost:4321";
  CHECK(env.api.handle(request).status == 200);
  Request page{.method = "GET", .path = "/", .host = "evil.example:4321"};
  CHECK(env.api.handle(page).status == 403);
}

TEST_CASE("an Origin must be the own origin") {
  ApiEnv env;
  Request request{.method = "GET",
                  .path = "/api/v1/status",
                  .host = std::format("127.0.0.1:{}", kPort),
                  .token = std::string(kToken)};
  for (const std::string origin :
       {"https://evil.example", "null", "http://127.0.0.1:4322", "https://127.0.0.1:4321"}) {
    request.origin = origin;
    CHECK(env.api.handle(request).status == 403);
  }
  request.origin = "http://127.0.0.1:4321";
  CHECK(env.api.handle(request).status == 200);
  request.origin = "http://localhost:4321";
  CHECK(env.api.handle(request).status == 200);
}

TEST_CASE("a public URL adds its Host and Origin and keeps the own ones") {
  const Request plain{.method = "GET",
                      .path = "/api/v1/status",
                      .host = "maior.localhost:1355",
                      .origin = "http://maior.localhost:1355",
                      .token = std::string(kToken)};
  CHECK(ApiEnv().api.handle(plain).status == 403);

  const ApiEnv env(parse_web_origin("http://maior.localhost:1355"));
  Request request = plain;
  CHECK(env.api.handle(request).status == 200);
  request.origin.reset();
  CHECK(env.api.handle(request).status == 200);
  request.host = std::format("127.0.0.1:{}", kPort);
  request.origin = std::format("http://localhost:{}", kPort);
  CHECK(env.api.handle(request).status == 200);

  for (const std::string host : {"maior.localhost", "maior.localhost:1356", "other.localhost:1355",
                                 "maior.localhost:1355.evil.example"}) {
    request.host = host;
    request.origin.reset();
    CHECK(env.api.handle(request).status == 403);
  }
  request.host = "maior.localhost:1355";
  for (const std::string origin :
       {"https://maior.localhost:1355", "http://maior.localhost", "http://evil.example"}) {
    request.origin = origin;
    CHECK(env.api.handle(request).status == 403);
  }
  request.origin.reset();
  request.token = "wrong";
  CHECK(env.api.handle(request).status == 403);
}

TEST_CASE("a token from outside must be long and plain") {
  CHECK_FALSE(token_problem(kToken));
  CHECK_FALSE(token_problem(make_token()));
  CHECK_FALSE(token_problem("Az09-_Az09-_Az09-_Az09-_Az09-_Az"));
  CHECK_THAT(*token_problem(""), ContainsSubstring("fewer than 32"));
  CHECK_THAT(*token_problem(std::string(31, 'a')), ContainsSubstring("fewer than 32"));
  CHECK_THAT(*token_problem(std::string(257, 'a')), ContainsSubstring("more than 256"));
  CHECK_THAT(*token_problem(std::string(31, 'a') + " "), ContainsSubstring("only have"));
  CHECK_THAT(*token_problem(std::string(31, 'a') + "&"), ContainsSubstring("only have"));
}

TEST_CASE("the instance guard rejects an action from a previous server with the same scan id") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.current.delete_enabled = true;
  const auto status = json(env.get("/api/v1/status"));
  CHECK(*status.find("map_instance")->string() == "local-map");
  const auto submit = [&](std::string instance) {
    return env.call("POST", "/api/v1/delete",
                    {{"id", "2"}, {"scan", "1"}, {"map_instance", std::move(instance)}});
  };
  const auto stale = submit("previous-map");
  CHECK(stale.status == 409);
  CHECK(error_code(stale) == "map_replaced");
  CHECK(env.backend.deletes.empty());
  CHECK(env.get("/api/v1/node", {{"id", "2"}, {"map_instance", "previous-map"}}).status == 409);
  CHECK(env.get("/api/v1/node",
                {{"id", "2"}, {"map_instance", "local-map"}, {"map_instance", "previous-map"}})
            .status == 400);
  CHECK(submit("local-map").status == 202);
  CHECK(env.backend.deletes.size() == 1);
}

TEST_CASE("the status has the build id of the page files") {
  const ApiEnv env;
  const std::string build = *json(env.get("/api/v1/status")).find("build")->string();
  CHECK(build.size() == 16);
  CHECK(build.find_first_not_of("0123456789abcdef") == std::string::npos);
  CHECK(build == build_id(kAssets));
  CHECK(build == *json(env.get("/api/v1/status")).find("build")->string());

  constexpr std::array changed{
      Asset{"index.html", "<!doctype html><title>t</title>"},
      Asset{"assets/app.js", "console.log(2)"},
  };
  constexpr std::array renamed{
      Asset{"index.html", "<!doctype html><title>t</title>"},
      Asset{"assets/app2.js", "console.log(1)"},
  };
  CHECK(build_id(changed) != build);
  CHECK(build_id(renamed) != build);
  CHECK(build_id(std::span<const Asset>()) != build);
}

TEST_CASE("static files need no token") {
  ApiEnv env;
  const Request page{.method = "GET", .path = "/", .host = "localhost:4321"};
  const Response index = env.api.handle(page);
  CHECK(index.status == 200);
  CHECK(index.content_type == "text/html; charset=utf-8");
  CHECK(index.body == "<!doctype html><title>t</title>");
  CHECK(std::ranges::find(index.headers,
                          std::pair<std::string, std::string>{"Referrer-Policy", "no-referrer"}) !=
        index.headers.end());
  const Response script = env.get("/assets/app.js");
  CHECK(script.status == 200);
  CHECK(script.content_type == "text/javascript; charset=utf-8");
  CHECK(env.get("/missing.js").status == 404);
  CHECK(env.get("/../etc/passwd").status == 404);
  CHECK(env.call("POST", "/").status == 405);
}

TEST_CASE("the page icon needs no token and keeps its bytes") {
  ApiEnv env;
  const Request icon{.method = "GET", .path = "/favicon.ico", .host = "127.0.0.1:4321"};
  const Response ico = env.api.handle(icon);
  CHECK(ico.status == 200);
  CHECK(ico.content_type == "image/x-icon");
  CHECK(ico.body == std::string("\0\0\1\0\3\0", 6));
  const Request png_request{.method = "GET", .path = "/favicon-32.png", .host = "127.0.0.1:4321"};
  const Response png = env.api.handle(png_request);
  CHECK(png.status == 200);
  CHECK(png.content_type == "image/png");
  CHECK(png.body.size() == 16);
  const Request api{.method = "GET", .path = "/api/v1/status", .host = "127.0.0.1:4321"};
  CHECK(env.api.handle(api).status == 403);
}

TEST_CASE("content types by extension") {
  CHECK(content_type("a/b.css") == "text/css; charset=utf-8");
  CHECK(content_type("x.svg") == "image/svg+xml");
  CHECK(content_type("x.woff2") == "font/woff2");
  CHECK(content_type("favicon.ico") == "image/x-icon");
  CHECK(content_type("favicon-32.png") == "image/png");
  CHECK(content_type("x.bin") == "application/octet-stream");
}

TEST_CASE("unknown endpoints and wrong methods") {
  ApiEnv env;
  CHECK(env.get("/api/v1/nothing").status == 404);
  CHECK(env.get("/api/v2/status").status == 404);
  CHECK(env.call("POST", "/api/v1/status").status == 405);
  CHECK(env.get("/api/v1/rescan").status == 405);
  CHECK(env.get("/api/v1/reveal", {{"id", "0"}}).status == 405);
  CHECK(env.call("PUT", "/api/v1/delete", {{"id", "1"}, {"scan", "1"}}).status == 405);
}

TEST_CASE("an unknown route reaches no handler") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.current.delete_enabled = true;
  for (const std::string path :
       {"/api/v1/revealx", "/api/v1/", "/api/v1", "/api/", "/api/v2/reveal", "/api/v1/reveal/",
        "/api/v1/Reveal", "/api/v1/deletex", "/api/v1/delete/", "/api//v1/reveal"}) {
    INFO(path);
    for (const std::string method : {"GET", "POST"}) {
      const Response response = env.call(method, path, {{"id", "1"}, {"scan", "1"}});
      CHECK(response.status == 404);
      CHECK(error_code(response) == "not_found");
    }
  }
  CHECK(env.backend.revealed.empty());
  CHECK(env.backend.deletes.empty());
  CHECK(env.backend.current.state == ScanState::ready);
}

TEST_CASE("every route has one handler for its method") {
  const auto routes = Api::routes();
  for (std::size_t i = 0; i < routes.size(); ++i) {
    INFO(routes[i].path);
    CHECK(routes[i].handler != nullptr);
    CHECK(routes[i].path.starts_with("/api/v1/"));
    CHECK((routes[i].method == "GET" || routes[i].method == "POST"));
    for (std::size_t j = i + 1; j < routes.size(); ++j) {
      CHECK_FALSE((routes[i].path == routes[j].path && routes[i].method == routes[j].method));
    }
  }
}

TEST_CASE("status of the first scan") {
  ApiEnv env;
  env.backend.current.scanning =
      Progress{.files = 10, .dirs = 2, .allocated = 4096, .elapsed_ms = 50};
  const Response response = env.get("/api/v1/status");
  CHECK(response.status == 200);
  CHECK(response.content_type == "application/json; charset=utf-8");
  CHECK(
      response.body ==
      R"({"state":"scanning","root_path":"/r","scan_id":null,)"
      R"("scanning":{"files":10,"dirs":2,"allocated":4096,"elapsed_ms":50,)"
      R"("expected":null,"map":null},)"
      R"("ready":null,"error":null,"cancelled":false,"volume":null,"build":")" +
          build_id(kAssets) +
          R"(","map_instance":"local-map","reveal_enabled":true,"delete_enabled":false,"review_enabled":false,"delete_state":"idle","set":null,"set_delete_state":"idle",)"
          R"("rules":null,"shape":null,"last_scan_saved":false,"ssh_sources":false})");
}

TEST_CASE("status of a scan gives the expected items and their source") {
  ApiEnv env;
  env.backend.current.scanning =
      Progress{.files = 10,
               .dirs = 2,
               .expected = ExpectedItems{.items = 13'670'000, .source = ExpectedSource::volume}};
  const JsonValue volume = json(env.get("/api/v1/status"));
  const JsonValue* expected = volume.find("scanning")->find("expected");
  CHECK(expected->find("items")->number()->count == 13'670'000);
  CHECK(*expected->find("source")->string() == "volume");

  env.backend.current.scanning->expected =
      ExpectedItems{.items = 7, .source = ExpectedSource::last_scan};
  const JsonValue last = json(env.get("/api/v1/status"));
  CHECK(*last.find("scanning")->find("expected")->find("source")->string() == "last_scan");
}

TEST_CASE("scan status reports the scanner system and its read error sample") {
  ApiEnv env;
  env.backend.current.system = "macOS";
  env.backend.make_ready(1, test::sample_tree());
  auto scan = std::make_shared<ReadyScan>(*env.backend.current.ready);
  scan->stats.denied = 1;
  scan->stats.shared_clones = true;
  scan->read_errors = {{.path = "/r/private", .listing = true, .denied = true},
                       {.path = "/r/gone\n\"file"}};
  env.backend.current.ready = scan;
  const auto status = json(env.get("/api/v1/status"));
  CHECK(*status.find("system")->string() == "macOS");
  CHECK(status.find("ready")->find("access_denied")->number()->count == 1);
  CHECK(*status.find("ready")->find("shared_clones")->boolean());
  const auto& issues = *status.find("ready")->find("read_errors")->array();
  REQUIRE(issues.size() == 2);
  CHECK(*issues[0].find("path")->string() == "/r/private");
  CHECK(*issues[0].find("kind")->string() == "read_dir");
  CHECK(*issues[0].find("denied")->boolean());
  CHECK(*issues[1].find("path")->string() == "/r/gone\n\"file");
  CHECK(*issues[1].find("kind")->string() == "entry");
  CHECK_FALSE(*issues[1].find("denied")->boolean());
  env.backend.make_ready(2, test::sample_tree());
  CHECK_FALSE(json(env.get("/api/v1/status")).find("ready")->find("read_errors"));
}

TEST_CASE("status of a ready scan and of a failed rescan") {
  ApiEnv env;
  env.backend.make_ready(3, test::sample_tree());
  env.backend.current.volume = Volume{.total = 994'000'000'000, .free = 112'000'000'000};
  CHECK(
      env.get("/api/v1/status").body ==
      R"({"state":"ready","root_path":"/r","scan_id":3,"scanning":null,)"
      R"("ready":{"files":4,"dirs":3,"allocated":1450,"logical":391,"errors":2,)"
      R"("elapsed_ms":120,"finished_unix_ms":1700000000000,"not_entered":{"count":0,"items":[]}},)"
      R"("error":null,"cancelled":false,)"
      R"("volume":{"total":994000000000,"free":112000000000},"build":")" +
          build_id(kAssets) +
          R"(","map_instance":"local-map","reveal_enabled":true,"delete_enabled":false,"review_enabled":false,"delete_state":"idle","set":null,"set_delete_state":"idle",)"
          R"("rules":null,"shape":null,"last_scan_saved":false,"ssh_sources":false})");
  env.backend.current.state = ScanState::failed;
  env.backend.current.error = "cannot scan /r: gone";
  const JsonValue failed = json(env.get("/api/v1/status"));
  CHECK(*failed.find("state")->string() == "failed");
  CHECK(*failed.find("error")->string() == "cannot scan /r: gone");
  CHECK(failed.find("scan_id")->number()->count == 3);
}

TEST_CASE("scan/folder keeps local ids, shared edges and an unknown age for every rect") {
  const FolderMap map{
      .id = 12,
      .width = 10.02,
      .height = 5,
      .rects = {{.node = kRoot, .kind = query::RectKind::dir, .box = {0, 0, 10.02, 5}},
                {.node = tree::NodeRef(1),
                 .parent = kRoot,
                 .depth = 1,
                 .color = 4,
                 .age = 2,
                 .box = {0, 0, 3.36, 5}},
                {.parent = kRoot,
                 .depth = 1,
                 .kind = query::RectKind::other,
                 .box = {3.36, 0, 6.66, 5}}}};
  CHECK(scan_folder_body(map) == R"({"id":12,"w":10,"h":5,"rects":[[0,-1,0,1,-1,0,0,10,5,-1],)"
                                 R"([1,0,1,0,4,0,0,3.4,5,-1],[-1,0,1,2,-1,3.4,0,6.6,5,-1]]})");
}

TEST_CASE("scan/folder: a folder too large is 413, all slots in use is 503 with a retry time") {
  ApiEnv env;
  const std::vector<std::pair<std::string, std::string>> params{
      {"id", "3"}, {"w", "10"}, {"h", "10"}};
  env.backend.folder_refusal = FolderRefusal::not_read;
  const Response not_read = env.get("/api/v1/scan/folder", params);
  CHECK(not_read.status == 404);
  CHECK(test::error_code(not_read) == "not_read");
  env.backend.folder_refusal = FolderRefusal::too_large;
  const Response large = env.get("/api/v1/scan/folder", params);
  CHECK(large.status == 413);
  CHECK(test::error_code(large) == "too_large");
  env.backend.folder_refusal = FolderRefusal::busy;
  const Response busy = env.get("/api/v1/scan/folder", params);
  CHECK(busy.status == 503);
  CHECK(test::error_code(busy) == "busy");
  CHECK(std::ranges::find(busy.headers, std::pair<std::string, std::string>{"Retry-After", "1"}) !=
        busy.headers.end());
}

TEST_CASE("data requests wait for a ready tree") {
  ApiEnv env;
  const Response response = env.get("/api/v1/node", {{"id", "0"}});
  CHECK(response.status == 503);
  CHECK(error_code(response) == "not_ready");
  CHECK(env.get("/api/v1/groups").status == 200);
}

TEST_CASE("a stale scan id gets 409 with the current id") {
  ApiEnv env;
  env.backend.make_ready(8, test::sample_tree());
  const Response stale = env.get("/api/v1/node", {{"id", "0"}, {"scan", "7"}});
  CHECK(stale.status == 409);
  CHECK(error_code(stale) == "stale_scan");
  CHECK(json(stale).find("scan_id")->number()->count == 8);
  CHECK(env.get("/api/v1/node", {{"id", "0"}, {"scan", "8"}}).status == 200);
  CHECK(env.get("/api/v1/node", {{"id", "0"}, {"scan", "x"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/reveal", {{"id", "0"}, {"scan", "7"}}).status == 409);
  CHECK(env.backend.revealed.empty());
}

TEST_CASE("a drive ownership review does not change immediate deletion") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.protected_paths = {"/r/a"};
  const auto a = test::find_child(*env.backend.current.ready->tree, kRoot, "a");
  const auto read = [&] { return env.get("/api/v1/node", {{"id", std::to_string(a.value())}}); };
  CHECK_FALSE(read().body.contains("can_review_owner"));
  env.backend.offer_review = true;
  CHECK_FALSE(read().body.contains("can_review_owner"));
  env.backend.current.delete_enabled = true;
  for (const auto& reply : {read(), env.get("/api/v1/resolve", {{"path", "/r/a"}})}) {
    REQUIRE(reply.status == 200);
    CHECK(reply.body.contains(R"("can_review_owner":true)"));
    CHECK(reply.body.contains(R"("deletable":false)"));
    CHECK(reply.body.contains(R"("protected":"a folder owned by another user or group")"));
    for (const auto* field : {"file_id", "creation_ticks", "account_sid", "owner_sid"}) {
      CHECK_FALSE(reply.body.contains(field));
    }
  }
  env.backend.protected_paths.clear();
  CHECK_FALSE(read().body.contains("can_review_owner"));
}

TEST_CASE("node info") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  const tree::Tree& tree = *env.backend.current.ready->tree;
  const auto a = test::find_child(tree, kRoot, "a");
  const auto response = env.get("/api/v1/node", {{"id", std::to_string(a.value())}});
  CHECK(response.status == 200);
  CHECK(response.body ==
        std::format(R"({{"scan_id":1,"id":{},"name":"a","path":"/r/a","kind":1,)"
                    R"("allocated":400,"logical":340,"files":2,"dirs":1,)"
                    R"("created":10,"modified":300,)"
                    R"("deletable":false,"protected":null,)"
                    R"("ancestors":[{{"id":0,"name":"/r"}}],"rules_state":"none","rule":null,)"
                    R"("inside":null,"places":[]}})",
                    a.value()));
  CHECK(env.get("/api/v1/node", {{"id", "99"}}).status == 404);
  CHECK(error_code(env.get("/api/v1/node", {{"id", "99"}})) == "not_found");
  CHECK(env.get("/api/v1/node", {{"id", std::to_string(tree::kNoNode.value())}}).status == 400);
  for (const std::string bad : {"", "-1", "abc", "1.5", "99999999999", " 1"}) {
    INFO(bad);
    CHECK(env.get("/api/v1/node", {{"id", bad}}).status == 400);
  }
  CHECK(env.get("/api/v1/node").status == 400);
}

TEST_CASE("node and resolve agree for the root, nested files and missing times") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  const tree::Tree& tree = *env.backend.current.ready->tree;
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const auto path = tree.path(tree::NodeRef(i));
    INFO(path);
    const auto by_id = env.get("/api/v1/node", {{"id", std::to_string(i)}});
    REQUIRE(by_id.status == 200);
    CHECK(by_id.body == env.get("/api/v1/resolve", {{"path", path}}).body);
  }
  const auto root = json(env.get("/api/v1/node", {{"id", "0"}}));
  CHECK(root.find("ancestors")->array()->empty());
  CHECK(root.find("dirs")->number()->count == 3);
  CHECK(root.find("modified")->number()->count == 300);
  const auto a = test::find_child(tree, kRoot, "a");
  const auto y = test::find_child(tree, a, "y");
  const auto file = env.get("/api/v1/resolve", {{"path", "/r/a/y"}});
  CHECK(file.body ==
        std::format(R"({{"scan_id":1,"id":{},"name":"y","path":"/r/a/y","kind":0,)"
                    R"("allocated":300,"logical":250,"files":1,"dirs":0,)"
                    R"("created":30,"modified":300,"deletable":false,"protected":null,)"
                    R"("ancestors":[{{"id":0,"name":"/r"}},{{"id":{},"name":"a"}}],)"
                    R"("rules_state":"none","rule":null,"inside":null,"places":[]}})",
                    y.value(), a.value()));
  const auto z = json(env.get("/api/v1/resolve", {{"path", "/r/z"}}));
  REQUIRE(z.find("created"));
  REQUIRE(z.find("modified"));
  CHECK(z.find("created")->is_null());
  CHECK(z.find("modified")->is_null());
}

TEST_CASE("children pages") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  const auto response = env.get("/api/v1/children", {{"id", "0"}, {"offset", "1"}, {"limit", "1"}});
  CHECK(response.status == 200);
  const tree::Tree& tree = *env.backend.current.ready->tree;
  const auto a = test::find_child(tree, kRoot, "a");
  CHECK(response.body ==
        std::format(R"({{"scan_id":1,"id":0,"total":3,"offset":1,"items":[)"
                    R"({{"id":{},"name":"a","kind":1,"allocated":400,"logical":340,"files":2,)"
                    R"("created":10,"modified":300,"group":-1,"deletable":false}}]}})",
                    a.value()));
  const JsonValue all = json(env.get("/api/v1/children", {{"id", "0"}}));
  CHECK(all.find("items")->array()->size() == 3);
  for (const JsonValue& item : *all.find("items")->array()) {
    INFO(*item.find("name")->string());
    if (*item.find("name")->string() == "z") {
      CHECK(item.find("created")->is_null());
      CHECK(item.find("modified")->is_null());
    } else {
      CHECK(item.find("created")->number());
      CHECK(item.find("modified")->number());
    }
  }
  CHECK(env.get("/api/v1/children", {{"id", "0"}, {"limit", "1000"}}).status == 200);
  CHECK(env.get("/api/v1/children", {{"id", "0"}, {"limit", "1001"}}).status == 400);
  CHECK(env.get("/api/v1/children", {{"id", "0"}, {"offset", "-2"}}).status == 400);
  CHECK(env.get("/api/v1/children", {{"id", "0"}, {"metric", "size"}}).status == 400);

  const auto names = [&](const std::string& metric) {
    std::vector<std::string> list;
    const JsonValue page = json(env.get("/api/v1/children", {{"id", "0"}, {"metric", metric}}));
    for (const JsonValue& item : *page.find("items")->array()) {
      list.push_back(*item.find("name")->string());
    }
    return list;
  };
  CHECK(names("allocated") == std::vector<std::string>{"b", "a", "z"});
  CHECK(names("logical") == std::vector<std::string>{"a", "z", "b"});
  CHECK(names("files") == std::vector<std::string>{"a", "b", "z"});
}

TEST_CASE("treemap response") {
  ApiEnv env;
  env.backend.make_ready(5, test::sample_tree());
  const Response response = env.get("/api/v1/treemap", {{"id", "0"},
                                                        {"w", "1600"},
                                                        {"h", "900.5"},
                                                        {"min_px", "2"},
                                                        {"label_w", "40"},
                                                        {"label_h", "16"}});
  CHECK(response.status == 200);
  const JsonValue map = json(response);
  CHECK(map.find("scan_id")->number()->count == 5);
  CHECK(map.find("w")->number()->value == 1600);
  CHECK(map.find("h")->number()->value == 900.5);
  CHECK(*map.find("truncated")->boolean() == false);
  const auto& rects = *map.find("rects")->array();
  REQUIRE(rects.size() == 7);
  const auto& first = *rects[0].array();
  REQUIRE(first.size() == 10);
  CHECK(first[0].number()->value == 0);
  CHECK(first[1].number()->value == -1);
  CHECK(first[2].number()->value == 0);
  CHECK(first[3].number()->value == 1);
  CHECK(first[4].number()->value == -1);
  CHECK(first[7].number()->value == 1600);
  CHECK(first[8].number()->value == 900.5);
  // The sample times are from 1970, years before the scan end of 2023.
  CHECK(first[9].number()->value == 5);
  for (const JsonValue& rect : rects) {
    for (const JsonValue& value : *rect.array()) {
      const double v = value.number()->value;
      CHECK(std::abs(v * 10 - std::round(v * 10)) < 1e-6);
    }
  }
  const auto& labels = *map.find("labels")->object();
  REQUIRE_FALSE(labels.empty());
  CHECK(labels[0].key == "0");
  CHECK(*labels[0].value.string() == "/r");
  CHECK(response.body.find("created") == std::string::npos);
  CHECK(response.body.find("modified") == std::string::npos);
}

TEST_CASE("treemap rects that touch share their edge exactly") {
  ApiEnv env;
  tree::TreeBuilder builder("/r");
  for (int i = 0; i < 40; ++i) {
    builder.add_file(kRoot, std::format("f{:02}", i), 1000 + 37 * i * i, 1);
  }
  env.backend.make_ready(1, std::move(builder).build());
  const JsonValue map = json(
      env.get("/api/v1/treemap", {{"id", "0"}, {"w", "1333.3"}, {"h", "777.7"}, {"min_px", "0"}}));
  const auto tenths = [](const JsonValue& v) { return std::lround(v.number()->value * 10); };
  const auto& rects = *map.find("rects")->array();
  REQUIRE(rects.size() == 41);
  std::vector<long> lefts{0};
  std::vector<long> tops{0};
  for (const JsonValue& rect : rects) {
    lefts.push_back(tenths(rect.array()->at(5)));
    tops.push_back(tenths(rect.array()->at(6)));
  }
  for (const JsonValue& rect : rects) {
    const auto& r = *rect.array();
    const long right = tenths(r[5]) + tenths(r[7]);
    const long bottom = tenths(r[6]) + tenths(r[8]);
    CHECK((right == 13333 || std::ranges::find(lefts, right) != lefts.end()));
    CHECK((bottom == 7777 || std::ranges::find(tops, bottom) != tops.end()));
  }
}

TEST_CASE("treemap with collapse and a label size") {
  ApiEnv env;
  tree::TreeBuilder builder("/r");
  const auto one = builder.add_dir(kRoot, "one");
  const auto two = builder.add_dir(one, "two");
  builder.add_file(two, "f1", 600, 600);
  builder.add_file(two, "f2", 200, 200);
  builder.add_file(kRoot, "x", 200, 200);
  env.backend.make_ready(2, std::move(builder).build());
  const tree::Tree& tree = *env.backend.current.ready->tree;
  const auto one_id = std::to_string(test::find_child(tree, kRoot, "one").value());
  const auto two_id = test::find_child(tree, test::find_child(tree, kRoot, "one"), "two").value();

  const JsonValue map = json(env.get("/api/v1/treemap", {{"id", "0"},
                                                         {"w", "100"},
                                                         {"h", "100"},
                                                         {"min_px", "0"},
                                                         {"collapse", "1"},
                                                         {"label_w", "30"},
                                                         {"label_h", "30"}}));
  const auto& rects = *map.find("rects")->array();
  REQUIRE(rects.size() == 5);  // root, one, f1, x, f2
  CHECK(rects[1].array()->at(5).number()->value == 0);
  const auto& f1 = *rects[2].array();
  CHECK(std::to_string(*f1[1].number()->count) == one_id);
  CHECK(f1[2].number()->count == 3);
  const JsonValue* chain = map.find("chains")->find(one_id);
  REQUIRE(chain != nullptr);
  REQUIRE(chain->array()->size() == 1);
  CHECK(chain->array()->at(0).number()->count == two_id);
  CHECK(*map.find("labels")->find(one_id)->string() == "one");
  CHECK(*map.find("labels")->find(std::to_string(two_id))->string() == "two");
  CHECK(map.find("values")->find(one_id)->number()->count == 800);
  CHECK(map.find("values")->find("0")->number()->count == 1000);
  CHECK(map.find("labels")->object()->size() == map.find("values")->object()->size());

  const JsonValue plain =
      json(env.get("/api/v1/treemap", {{"id", "0"}, {"w", "100"}, {"h", "100"}}));
  CHECK(plain.find("chains")->object()->empty());
  CHECK(plain.find("labels")->object()->empty());
  CHECK(plain.find("rects")->array()->at(1).array()->at(6).number()->value == 0);
}

TEST_CASE("file groups are made one time for many threads") {
  const tree::Tree tree = test::sample_tree();
  FileGroups cache;
  std::vector<const std::int8_t*> seen(4);
  std::vector<std::thread> threads;
  for (std::size_t i = 0; i < seen.size(); ++i) {
    threads.emplace_back([&, i] { seen[i] = cache.of(tree).data(); });
  }
  for (std::thread& thread : threads) thread.join();
  for (const auto* data : seen) CHECK(data == seen[0]);
  CHECK(cache.of(tree).size() == tree.size());
}

TEST_CASE("breakdown by file group") {
  ApiEnv env;
  tree::TreeBuilder builder("/r");
  builder.add_file(kRoot, "a.jpg", 4096, 4000);
  builder.add_file(builder.add_dir(kRoot, "src"), "m.cpp", 8192, 100);
  env.backend.make_ready(3, std::move(builder).build());
  const JsonValue all = json(env.get("/api/v1/breakdown", {{"id", "0"}}));
  CHECK(all.find("scan_id")->number()->count == 3);
  CHECK(all.find("id")->number()->count == 0);
  const auto& groups = *all.find("groups")->array();
  REQUIRE(groups.size() == query::kGroupCount);
  for (std::size_t i = 0; i < groups.size(); ++i) {
    CHECK(groups[i].find("group")->number()->count == i);
  }
  const auto images = static_cast<std::size_t>(query::group_of("x.jpg"));
  CHECK(groups[images].find("allocated")->number()->count == 4096);
  CHECK(groups[images].find("logical")->number()->count == 4000);
  CHECK(groups[images].find("files")->number()->count == 1);
  CHECK(groups[0].find("files")->number()->count == 0);
  const auto& ages = *all.find("ages")->array();
  REQUIRE(ages.size() == query::kAgeClassCount + 1);
  for (std::size_t i = 0; i < query::kAgeClassCount; ++i) {
    CHECK(ages[i].find("age")->number()->value == static_cast<double>(i));
  }
  CHECK(ages.back().find("age")->number()->value == -1);
  std::uint64_t sum = 0;
  for (const JsonValue& age : ages) sum += *age.find("allocated")->number()->count;
  CHECK(sum == 4096 + 8192);
  CHECK(ages.back().find("files")->number()->count == 2);

  CHECK(env.get("/api/v1/breakdown", {{"id", "99"}}).status == 404);
  CHECK(env.get("/api/v1/breakdown", {}).status == 400);
  CHECK(env.get("/api/v1/breakdown", {{"id", "0"}, {"scan", "2"}}).status == 409);
}

TEST_CASE("treemap limits") {
  ApiEnv env;
  env.backend.make_ready(5, test::random_tree(3, 5000));
  using Params = std::vector<std::pair<std::string, std::string>>;
  const auto with = [](Params extra) {
    Params params{{"id", "0"}, {"w", "800"}, {"h", "600"}};
    for (auto& p : extra) {
      std::erase_if(params, [&](const auto& old) { return old.first == p.first; });
      params.push_back(p);
    }
    return params;
  };
  CHECK(env.get("/api/v1/treemap", with({})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"max_rects", "100001"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"max_rects", "0"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"w", "0"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"w", "16385"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"h", "16384"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"h", "nan"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"w", "1e3"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"min_px", "-1"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"metric", "logical"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"metric", "files"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"metric", "dirs"}})).status == 400);
  // Older pages send a frame; it is ignored.
  CHECK(env.get("/api/v1/treemap", with({{"frame", "none"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"frame", "strips"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"collapse", "1"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"collapse", "2"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"label_w", "40"}})).status == 200);
  CHECK(env.get("/api/v1/treemap", with({{"label_h", "-1"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"label_w", "2.5"}})).status == 400);
  CHECK(env.get("/api/v1/treemap", {{"id", "0"}, {"w", "800"}}).status == 400);
  CHECK(env.get("/api/v1/treemap", with({{"id", "123456"}})).status == 404);

  const JsonValue cut =
      json(env.get("/api/v1/treemap", with({{"max_rects", "100"}, {"min_px", "1"}})));
  CHECK(cut.find("rects")->array()->size() <= 100);
  CHECK(*cut.find("truncated")->boolean());
}

TEST_CASE("groups") {
  ApiEnv env;
  const JsonValue body = json(env.get("/api/v1/groups"));
  const auto& groups = *body.find("groups")->array();
  REQUIRE(groups.size() == query::kGroupCount);
  CHECK(*groups[0].find("name")->string() == "other");
  CHECK(*groups[1].find("name")->string() == "images");
}

TEST_CASE("scan/mount accepts one pinned node, never a path") {
  ApiEnv env;
  env.backend.make_ready(5, test::sample_tree());
  const std::string endpoint = "/api/v1/scan/mount";
  CHECK(env.get(endpoint, {{"scan", "5"}, {"id", "2"}}).status == 405);
  using Pairs = std::vector<std::pair<std::string, std::string>>;
  for (const auto& params : std::vector<Pairs>{{},
                                               {{"scan", "5"}},
                                               {{"id", "2"}},
                                               {{"scan", "5"}, {"id", "-1"}},
                                               {{"scan", "5"}, {"id", "4294967295"}},
                                               {{"scan", "abc"}, {"id", "2"}},
                                               {{"scan", "5"}, {"path", "/r/a"}},
                                               {{"scan", "5"}, {"id", "2"}, {"path", "/r/a"}},
                                               {{"scan", "5"}, {"id", "2"}, {"scan", "6"}},
                                               {{"scan", "5"}, {"id", "2"}, {"id", "3"}}}) {
    const auto response = env.call("POST", endpoint, params);
    CHECK(response.status == 400);
    CHECK(error_code(response) == "bad_parameter");
  }
  CHECK(env.backend.mounts.empty());
  const auto request = [&] {
    return env.call("POST", endpoint, {{"scan", "5"}, {"id", "2"}, {"map_instance", "local-map"}});
  };
  const auto ok = request();
  CHECK(ok.status == 202);
  CHECK(ok.body == R"({"started":true})");
  REQUIRE(env.backend.mounts.size() == 1);
  CHECK(env.backend.mounts.front().first == 5);
  CHECK(env.backend.mounts.front().second == 2);
  env.backend.mount_start = MountStart::stale_scan;
  CHECK(json(request()).find("scan_id")->number()->count == 5);
  for (const auto& [state, status, code] :
       std::vector<std::tuple<MountStart, int, std::string_view>>{
           {MountStart::not_ready, 503, "not_ready"},
           {MountStart::not_found, 404, "not_found"},
           {MountStart::not_mount, 409, "not_mount"},
           {MountStart::protected_mount, 409, "protected_mount"},
           {MountStart::scan_running, 409, "scan_running"},
           {MountStart::delete_running, 409, "delete_running"},
           {MountStart::unsupported, 501, "not_supported"}}) {
    env.backend.mount_start = state;
    const auto refused = request();
    CHECK(refused.status == status);
    CHECK(error_code(refused) == code);
  }
}

TEST_CASE("status distinguishes the current addition from already crossed mounts") {
  ApiEnv env;
  env.backend.make_ready(5, test::sample_tree());
  auto ready = std::make_shared<ReadyScan>(*env.backend.current.ready);
  ready->crossed_mounts = {{"/r/a", 400}};
  ready->skipped_mounts = {{.path = "/r/a/empty", .identity = {9, 1234567}, .mount_id = 7654321}};
  env.backend.current.ready = ready;
  env.backend.current.state = ScanState::scanning;
  env.backend.current.scanning = Progress{.mount = ScanningMount{tree::NodeRef(7), "/r/a/empty"}};
  const auto response = env.get("/api/v1/status");
  CHECK(response.body.contains(R"("mount":{"id":7,"path":"/r/a/empty"})"));
  CHECK(response.body.contains(R"("crossed_mounts":[{"path":"/r/a","allocated":400}])"));
  CHECK_FALSE(response.body.contains("1234567"));
  CHECK_FALSE(response.body.contains("7654321"));
}

TEST_CASE("rescan starts once") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  const Response started = env.call("POST", "/api/v1/rescan");
  CHECK(started.status == 202);
  CHECK(started.body == R"({"started":true})");
  const Response again = env.call("POST", "/api/v1/rescan");
  CHECK(again.status == 409);
  CHECK(error_code(again) == "scan_running");
}

TEST_CASE("a running scan can be stopped, and a stop without a scan is refused") {
  ApiEnv env;
  env.backend.current.state = ScanState::failed;
  const Response idle = env.call("POST", "/api/v1/scan/cancel");
  CHECK(idle.status == 409);
  CHECK(error_code(idle) == "no_scan");

  env.backend.current.state = ScanState::scanning;
  const Response first = env.call("POST", "/api/v1/scan/cancel");
  CHECK(first.status == 202);
  CHECK(first.body == R"({"stopping":true})");
  const JsonValue cancelled = json(env.get("/api/v1/status"));
  CHECK(*cancelled.find("state")->string() == "cancelled");
  CHECK(*cancelled.find("cancelled")->boolean() == true);
  CHECK(cancelled.find("scan_id")->is_null());

  env.backend.make_ready(1, test::sample_tree());
  REQUIRE(env.call("POST", "/api/v1/rescan").status == 202);
  CHECK(env.call("POST", "/api/v1/scan/cancel").status == 202);
  const JsonValue kept = json(env.get("/api/v1/status"));
  CHECK(*kept.find("state")->string() == "ready");
  CHECK(*kept.find("cancelled")->boolean() == true);
  CHECK(kept.find("scan_id")->number()->count == 1);
  CHECK(env.get("/api/v1/scan/cancel").status == 405);
}

TEST_CASE("reveal takes the path from the tree") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  const auto a = test::find_child(*env.backend.current.ready->tree, kRoot, "a");
  const Response response = env.call("POST", "/api/v1/reveal", {{"id", std::to_string(a.value())}});
  CHECK(response.status == 204);
  CHECK(response.body.empty());
  CHECK(env.backend.revealed == std::vector<std::string>{"/r/a"});
  CHECK(env.call("POST", "/api/v1/reveal", {{"path", "/etc"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/reveal", {{"id", "77"}}).status == 404);
  CHECK(env.backend.revealed.size() == 1);
}

TEST_CASE("without reveal the route answers 501 and starts nothing") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.current.reveal_enabled = false;
  const Response response = env.call("POST", "/api/v1/reveal", {{"id", "0"}});
  CHECK(response.status == 501);
  CHECK(response.body.contains("\"not_supported\""));
  CHECK(env.backend.revealed.empty());
  CHECK(env.get("/api/v1/status").body.contains("\"reveal_enabled\":false"));
}

TEST_CASE("resolve finds a path in the tree") {
  ApiEnv env;
  env.backend.make_ready(2, test::sample_tree());
  const Response found = env.get("/api/v1/resolve", {{"path", "/r/a/empty"}});
  CHECK(found.status == 200);
  const JsonValue body = json(found);
  CHECK(*body.find("path")->string() == "/r/a/empty");
  CHECK(body.find("ancestors")->array()->size() == 2);
  const Response missing = env.get("/api/v1/resolve", {{"path", "/r/nothing"}});
  CHECK(missing.status == 404);
  CHECK(error_code(missing) == "not_found");
  CHECK(env.get("/api/v1/resolve", {{"path", "/elsewhere"}}).status == 404);
  CHECK(env.get("/api/v1/resolve", {{"path", "r/a"}}).status == 400);
  CHECK(env.get("/api/v1/resolve").status == 400);
}

TEST_CASE("names that are not UTF-8 stay valid JSON") {
  tree::TreeBuilder builder("/r");
  builder.add_file(kRoot, "bad\xff\"name", 10, 10);
  ApiEnv env;
  env.backend.make_ready(1, std::move(builder).build());
  const Response response = env.get("/api/v1/children", {{"id", "0"}});
  CHECK_THAT(json(response).find("items")->array()->front().find("name")->string()->c_str(),
             ContainsSubstring("\"name"));
}

}  // namespace
}  // namespace maior::api

namespace maior::api {
namespace {

TEST_CASE("delete is refused when it is off") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  const Response post = env.call("POST", "/api/v1/delete", {{"id", "1"}, {"scan", "1"}});
  CHECK(post.status == 403);
  CHECK(error_code(post) == "delete_off");
  const Response get = env.get("/api/v1/delete");
  CHECK(get.status == 403);
  CHECK(error_code(get) == "delete_off");
  CHECK(env.backend.deletes.empty());
  const JsonValue a = json(env.get("/api/v1/node", {{"id", "1"}}));
  CHECK(*a.find("deletable")->boolean() == false);
  CHECK(a.find("protected")->is_null());
}

TEST_CASE("a delete takes the node id and the scan id") {
  ApiEnv env;
  env.backend.make_ready(4, test::sample_tree());
  env.backend.current.delete_enabled = true;
  const Response started = env.call("POST", "/api/v1/delete", {{"id", "2"}, {"scan", "4"}});
  CHECK(started.status == 202);
  CHECK(started.body == R"({"started":true})");
  CHECK(env.backend.deletes == std::vector<std::pair<std::uint64_t, std::uint32_t>>{{4, 2}});
  CHECK(env.call("POST", "/api/v1/delete", {{"id", "2"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/delete", {{"scan", "4"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/delete", {{"id", "x"}, {"scan", "4"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/delete", {{"path", "/r/a"}, {"scan", "4"}}).status == 400);
  CHECK(env.backend.deletes.size() == 1);
}

TEST_CASE("a delete can tag its progress without changing the target or supplying consent") {
  ApiEnv env;
  env.backend.current.delete_enabled = true;
  const std::string path = "/api/v1/delete";
  for (const auto& value : {"", "0", "-2", "1.5", "9007199254740992", "x"}) {
    CHECK(env.call("POST", path, {{"id", "2"}, {"scan", "4"}, {"attempt", value}}).status == 400);
  }
  CHECK(env.call("POST", path, {{"id", "2"}, {"scan", "4"}, {"attempt", "5"}, {"attempt", "6"}})
            .status == 400);
  CHECK(env.backend.deletes.empty());
  CHECK(env.call("POST", path, {{"id", "2"}, {"scan", "4"}, {"attempt", "49"}}).status == 202);
  CHECK(env.backend.deletes == std::vector<std::pair<std::uint64_t, std::uint32_t>>{{4, 2}});
  env.backend.progress.state = DeleteState::confirming;
  env.backend.progress.busy = true;
  const auto progress = json(env.get(path));
  REQUIRE(progress.find("attempt"));
  CHECK(progress.find("attempt")->number()->count == 49);
  REQUIRE(progress.find("busy"));
  CHECK(*progress.find("busy")->boolean());
}

TEST_CASE("each refusal of a delete has its status and code") {
  ApiEnv env;
  env.backend.make_ready(4, test::sample_tree());
  env.backend.current.delete_enabled = true;
  const std::array cases{
      std::tuple{DeleteError::off, 403, "delete_off"},
      std::tuple{DeleteError::delete_running, 409, "delete_running"},
      std::tuple{DeleteError::scan_running, 409, "scan_running"},
      std::tuple{DeleteError::not_ready, 503, "not_ready"},
      std::tuple{DeleteError::stale_scan, 409, "stale_scan"},
      std::tuple{DeleteError::not_found, 404, "not_found"},
      std::tuple{DeleteError::protected_item, 409, "protected"},
      std::tuple{DeleteError::changed, 409, "changed"},
  };
  for (const auto& [kind, status, code] : cases) {
    INFO(code);
    env.backend.refusal = DeleteRefusal{.error = kind, .message = "why", .scan_id = 5};
    const Response response = env.call("POST", "/api/v1/delete", {{"id", "2"}, {"scan", "4"}});
    CHECK(response.status == status);
    CHECK(error_code(response) == code);
  }
}

TEST_CASE("node and resolve say whether the item may be deleted") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.current.delete_enabled = true;
  const JsonValue root = json(env.get("/api/v1/node", {{"id", "0"}}));
  CHECK(*root.find("deletable")->boolean() == false);
  CHECK(*root.find("protected")->string() == "the scanned folder");
  const JsonValue a = json(env.get("/api/v1/resolve", {{"path", "/r/a"}}));
  CHECK(*a.find("deletable")->boolean() == true);
  CHECK(a.find("protected")->is_null());
}

TEST_CASE("children say whether each item may be deleted, with the reason when not") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.protected_paths = {"/r/b"};
  const auto items = [&] {
    const JsonValue all = json(env.get("/api/v1/children", {{"id", "0"}}));
    std::vector<std::tuple<std::string, bool, std::string>> out;
    for (const JsonValue& item : *all.find("items")->array()) {
      const JsonValue* reason = item.find("protected");
      out.emplace_back(*item.find("name")->string(), *item.find("deletable")->boolean(),
                       reason ? *reason->string() : "");
    }
    return out;
  };
  using Row = std::tuple<std::string, bool, std::string>;
  // Delete off: nothing may be deleted, the reason of a protected item still comes.
  CHECK(items() ==
        std::vector<Row>{{"b", false, "a system folder"}, {"a", false, ""}, {"z", false, ""}});
  env.backend.current.delete_enabled = true;
  CHECK(items() ==
        std::vector<Row>{{"b", false, "a system folder"}, {"a", true, ""}, {"z", true, ""}});
  // The same answer as node for each child.
  const JsonValue b = json(env.get("/api/v1/resolve", {{"path", "/r/b"}}));
  CHECK(*b.find("deletable")->boolean() == false);
  CHECK(*b.find("protected")->string() == "a system folder");
}

TEST_CASE("the progress of a delete") {
  ApiEnv env;
  env.backend.current.delete_enabled = true;
  CHECK(
      env.get("/api/v1/delete").body ==
      R"({"state":"idle","id":null,"scan_id":null,"path":null,)"
      R"("total":{"files":0,"bytes":0},"removed":{"files":0,"bytes":0},"current":null,)"
      R"("errors":0,"causes":{"permission_denied":0,"locked":0,"other":0},"messages":[],"problem":null,"log_error":null,"result":null,"rescan":false,"elapsed_ms":0})");
  env.backend.progress = DeleteProgress{
      .state = DeleteState::removing,
      .scan_id = 3,
      .node = tree::NodeRef(5),
      .path = "/r/a",
      .total_files = 10,
      .total_bytes = 4000,
      .removed_files = 4,
      .removed_bytes = 1000,
      .current = "b",
      .elapsed_ms = 40,
  };
  CHECK(
      env.get("/api/v1/delete").body ==
      R"({"state":"removing","id":5,"scan_id":3,"path":"/r/a",)"
      R"("total":{"files":10,"bytes":4000},"removed":{"files":4,"bytes":1000},"current":"b",)"
      R"("errors":0,"causes":{"permission_denied":0,"locked":0,"other":0},"messages":[],"problem":null,"log_error":null,"result":null,"rescan":false,"elapsed_ms":40})");
  env.backend.progress.state = DeleteState::done;
  env.backend.progress.current.clear();
  env.backend.progress.new_scan_id = 4;
  env.backend.progress.parent = tree::NodeRef(0);
  const JsonValue done = json(env.get("/api/v1/delete"));
  CHECK(*done.find("state")->string() == "done");
  CHECK(done.find("result")->find("scan_id")->number()->count == 4);
  CHECK(done.find("result")->find("parent_id")->number()->count == 0);
  env.backend.progress.state = DeleteState::failed;
  env.backend.progress.new_scan_id.reset();
  env.backend.progress.errors = 2;
  env.backend.progress.messages = {"a/x: Permission denied", "a: Directory not empty"};
  env.backend.progress.rescan = true;
  const JsonValue failed = json(env.get("/api/v1/delete"));
  CHECK(*failed.find("state")->string() == "failed");
  CHECK(failed.find("errors")->number()->count == 2);
  CHECK(*failed.find("rescan")->boolean() == true);
  CHECK(failed.find("result")->is_null());
}

TEST_CASE("delete diagnostics distinguish empty text from an absent message") {
  ApiEnv env;
  env.backend.current.delete_enabled = true;
  env.backend.progress.state = DeleteState::failed;
  env.backend.progress.problem = "";
  env.backend.progress.log_error = "cannot write \"deletions\"";
  const auto failed = json(env.get("/api/v1/delete"));
  REQUIRE(failed.find("problem")->string());
  CHECK(failed.find("problem")->string()->empty());
  CHECK(*failed.find("log_error")->string() == *env.backend.progress.log_error);
  CHECK(failed.find("current")->is_null());
}

TEST_CASE("status tells whether delete is on and its state") {
  ApiEnv env;
  env.backend.current.delete_enabled = true;
  env.backend.current.delete_state = DeleteState::confirming;
  const JsonValue status = json(env.get("/api/v1/status"));
  CHECK(*status.find("delete_enabled")->boolean() == true);
  CHECK(*status.find("delete_state")->string() == "confirming");
}

TEST_CASE("no rescan while a delete runs") {
  ApiEnv env;
  env.backend.make_ready(1, test::sample_tree());
  env.backend.deleting = true;
  const Response response = env.call("POST", "/api/v1/rescan");
  CHECK(response.status == 409);
  CHECK(error_code(response) == "delete_running");
}

}  // namespace
}  // namespace maior::api
