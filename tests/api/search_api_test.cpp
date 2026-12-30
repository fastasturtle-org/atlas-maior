#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <memory>
#include <string>
#include <vector>

#include "api/api.h"
#include "support/json_body.h"
#include "support/sample_tree.h"
#include "tree/builder.h"
#include "util/json_value.h"

namespace maior::api {
namespace {

using tree::kRoot;

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

class ReadOnlyBackend final : public Backend {
 public:
  [[nodiscard]] Status status() const override {
    return {
        .state = scan ? ScanState::ready : ScanState::scanning, .root_path = "/r", .ready = scan};
  }
  [[nodiscard]] std::shared_ptr<const ReadyScan> ready() const override { return scan; }
  RescanStart start_rescan() override { return RescanStart::scan_running; }
  bool reveal(const std::string&) override { return false; }
  [[nodiscard]] bool delete_enabled() const override { return false; }
  [[nodiscard]] std::optional<std::string> protection(std::string_view) const override {
    return std::nullopt;
  }
  std::expected<void, DeleteRefusal> start_delete(std::uint64_t, tree::NodeRef,
                                                  std::uint64_t) override {
    return std::unexpected(DeleteRefusal{});
  }
  [[nodiscard]] DeleteProgress delete_progress() const override { return {}; }

  std::shared_ptr<const ReadyScan> scan;
};

struct SearchEnv {
  SearchEnv() : api(backend, AccessRules{.token = std::string(kToken), .port = kPort}, {}) {}

  void make_ready(std::uint64_t id, tree::Tree tree) {
    backend.scan = std::make_shared<const ReadyScan>(
        ReadyScan{.id = id, .tree = std::make_shared<const tree::Tree>(std::move(tree))});
  }

  [[nodiscard]] Response get(std::vector<std::pair<std::string, std::string>> params,
                             std::string method = "GET") const {
    return api.handle(Request{
        .method = std::move(method),
        .path = "/api/v1/search",
        .params = std::move(params),
        .host = std::format("127.0.0.1:{}", kPort),
        .token = std::string(kToken),
    });
  }

  ReadOnlyBackend backend;
  Api api;
};

using test::error_code;
using test::json;

tree::Tree notes_tree() {
  tree::TreeBuilder builder("/r");
  const auto a = builder.add_dir(kRoot, "a", 0, {.created = 1, .modified = 2});
  builder.add_file(a, "notes.txt", 4096, 100, {.created = 5, .modified = 1700000000});
  builder.add_file(kRoot, "Notes", 10, 10);
  builder.add_dir(kRoot, "b");
  return std::move(builder).build();
}

TEST_CASE("search is a GET route") {
  const auto routes = Api::routes();
  CHECK(std::ranges::any_of(
      routes, [](const Api::Route& r) { return r.path == "/api/v1/search" && r.method == "GET"; }));
  SearchEnv env;
  env.make_ready(1, notes_tree());
  CHECK(env.get({{"q", "notes"}}, "POST").status == 405);
}

TEST_CASE("search answers items with the parent and the size") {
  SearchEnv env;
  env.make_ready(3, notes_tree());
  const Response response = env.get({{"q", "notes.txt"}});
  CHECK(response.status == 200);
  CHECK(response.content_type == "application/json; charset=utf-8");
  const tree::Tree& tree = *env.backend.scan->tree;
  const auto a = test::find_child(tree, kRoot, "a");
  const auto notes = test::find_child(tree, a, "notes.txt");
  CHECK(response.body ==
        std::format(R"({{"scan_id":3,"total":1,"truncated":false,"items":[{{"id":{},)"
                    R"("name":"notes.txt","kind":0,"parent_id":{},"parent_path":"/r/a",)"
                    R"("allocated":4096,"modified":1700000000}}]}})",
                    notes.value(), a.value()));

  const JsonValue both = json(env.get({{"q", "NOTES"}}));
  CHECK(both.find("total")->number()->count == 2);
  const auto& items = *both.find("items")->array();
  REQUIRE(items.size() == 2);
  CHECK(*items[0].find("name")->string() == "Notes");
  CHECK(*items[0].find("parent_path")->string() == "/r");
  CHECK(items[0].find("modified")->is_null());
}

TEST_CASE("search has a limit and says when it cut the list") {
  tree::TreeBuilder builder("/r");
  for (int i = 0; i < 300; ++i) builder.add_file(kRoot, std::format("log{}", i), i, i);
  SearchEnv env;
  env.make_ready(1, std::move(builder).build());
  const JsonValue ten = json(env.get({{"q", "log"}, {"limit", "10"}}));
  CHECK(ten.find("total")->number()->count == 300);
  CHECK(*ten.find("truncated")->boolean());
  REQUIRE(ten.find("items")->array()->size() == 10);
  CHECK(*ten.find("items")->array()->front().find("name")->string() == "log299");
  CHECK(json(env.get({{"q", "log"}})).find("items")->array()->size() == 50);
  CHECK(json(env.get({{"q", "log"}, {"limit", "200"}})).find("items")->array()->size() == 200);
  CHECK(env.get({{"q", "log"}, {"limit", "201"}}).status == 400);
  CHECK(env.get({{"q", "log"}, {"limit", "0"}}).status == 400);
}

TEST_CASE("search refuses a query that is too short or too long") {
  SearchEnv env;
  env.make_ready(1, notes_tree());
  for (const std::string q : {"", "a", "  a  ", "   ", "\xc3\xa9"}) {
    INFO(q);
    const Response response = env.get({{"q", q}});
    CHECK(response.status == 400);
    CHECK(error_code(response) == "bad_parameter");
  }
  CHECK(env.get({}).status == 400);
  CHECK(env.get({{"q", "a b"}}).status == 200);
  CHECK(env.get({{"q", "\xc3\xa9t"}}).status == 200);
  CHECK(env.get({{"q", std::string(256, 'x')}}).status == 200);
  CHECK(env.get({{"q", std::string(257, 'x')}}).status == 400);
}

TEST_CASE("search under a node") {
  SearchEnv env;
  env.make_ready(1, notes_tree());
  const tree::Tree& tree = *env.backend.scan->tree;
  const auto a = test::find_child(tree, kRoot, "a");
  const JsonValue inside = json(env.get({{"q", "notes"}, {"under", std::to_string(a.value())}}));
  CHECK(inside.find("total")->number()->count == 1);
  const Response unknown = env.get({{"q", "notes"}, {"under", "999"}});
  CHECK(unknown.status == 404);
  CHECK(error_code(unknown) == "not_found");
  CHECK(env.get({{"q", "notes"}, {"under", "x"}}).status == 400);
}

TEST_CASE("search needs a ready tree of the asked scan") {
  SearchEnv env;
  const Response waiting = env.get({{"q", "notes"}});
  CHECK(waiting.status == 503);
  CHECK(error_code(waiting) == "not_ready");
  env.make_ready(5, notes_tree());
  const Response stale = env.get({{"q", "notes"}, {"scan", "4"}});
  CHECK(stale.status == 409);
  CHECK(error_code(stale) == "stale_scan");
  CHECK(env.get({{"q", "notes"}, {"scan", "5"}}).status == 200);
}

}  // namespace
}  // namespace maior::api
