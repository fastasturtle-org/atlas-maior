// The treemap of only the delete set.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <format>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "api/api.h"
#include "api/set_parts.h"
#include "rules/rule_trees.h"
#include "support/json_body.h"
#include "tree/builder.h"
#include "util/json_value.h"

namespace maior::api {
namespace {

using tree::NodeRef;

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

class MapBackend final : public Backend {
 public:
  explicit MapBackend(tree::Tree tree) {
    auto ready = std::make_shared<ReadyScan>();
    ready->id = 4;
    ready->tree = std::make_shared<const tree::Tree>(std::move(tree));
    scan = std::move(ready);
  }

  [[nodiscard]] Status status() const override { return {}; }
  [[nodiscard]] std::shared_ptr<const ReadyScan> ready() const override { return scan; }
  RescanStart start_rescan() override { return RescanStart::started; }
  bool reveal(const std::string&) override { return true; }
  [[nodiscard]] bool delete_enabled() const override { return deletion; }
  [[nodiscard]] std::optional<std::string> protection(std::string_view) const override {
    return std::nullopt;
  }
  std::expected<void, DeleteRefusal> start_delete(std::uint64_t, NodeRef, std::uint64_t) override {
    return {};
  }
  [[nodiscard]] DeleteProgress delete_progress() const override { return {}; }
  [[nodiscard]] std::expected<SetView, DeleteRefusal> delete_set(bool) const override {
    ++views;
    return set;
  }

  // A member by its path below the root, with kept items, as the server gives it.
  void add(std::string_view below, std::vector<std::string_view> kept = {}) {
    const tree::Tree& tree = *scan->tree;
    SetMember member{.path = std::format("/r/{}", below), .node = test::at(tree, below)};
    for (const std::string_view item : kept) {
      member.kept.push_back(
          SetKept{.path = std::format("/r/{}", item), .node = test::at(tree, item)});
    }
    set.members.push_back(std::move(member));
  }

  std::shared_ptr<const ReadyScan> scan;
  SetView set{.scan_id = 4, .revision = 17};
  bool deletion = true;
  mutable int views = 0;
};

struct Env {
  explicit Env(std::initializer_list<std::string_view> entries)
      : Env(test::rule_tree("/r", entries)) {}

  explicit Env(tree::Tree tree)
      : backend(std::move(tree)),
        api(backend, AccessRules{.token = std::string(kToken), .port = kPort}, {}) {}

  [[nodiscard]] Response map(std::vector<std::pair<std::string, std::string>> extra = {}) const {
    // The first value of a parameter counts: the extra ones come first.
    std::vector<std::pair<std::string, std::string>> params = std::move(extra);
    params.insert(params.end(),
                  {{"id", "0"}, {"w", "400"}, {"h", "300"}, {"min_px", "0"}, {"label_w", "0"}});
    return api.handle(Request{.method = "GET",
                              .path = "/api/v1/treemap",
                              .params = std::move(params),
                              .host = std::format("127.0.0.1:{}", kPort),
                              .token = std::string(kToken)});
  }

  [[nodiscard]] NodeRef at(std::string_view below) const {
    return test::at(*backend.scan->tree, below);
  }

  MapBackend backend;
  Api api;
};

using test::json;

std::set<std::int64_t> rect_ids(const JsonValue& body) {
  std::set<std::int64_t> ids;
  for (const JsonValue& rect : *body.find("rects")->array()) {
    ids.insert(static_cast<std::int64_t>((*rect.array())[0].number()->value));
  }
  return ids;
}

std::uint64_t value_of(const JsonValue& body, NodeRef node) {
  const JsonValue* value = body.find("values")->find(std::to_string(node.value()));
  REQUIRE(value != nullptr);
  return *value->number()->count;
}

std::uint64_t count(const JsonValue& body, std::string_view key) {
  return *body.find("set")->find(key)->number()->count;
}

TEST_CASE("the map of the set shows only members, without kept items") {
  Env env({"t/a/f1=100", "t/a/k/f=30", "t/b/f=200", "u/x=50", "u/y=60"});
  env.backend.add("t/a", {"t/a/k"});
  env.backend.add("u/x");
  const Response response = env.map({{"set", "1"}});
  REQUIRE(response.status == 200);
  const JsonValue body = json(response);
  const std::set<std::int64_t> ids = rect_ids(body);
  for (const std::string_view shown : {"", "t", "t/a", "t/a/f1", "u", "u/x"}) {
    INFO(shown);
    CHECK(ids.contains(env.at(shown).value()));
  }
  for (const std::string_view hidden : {"t/b", "t/b/f", "t/a/k", "t/a/k/f", "u/y"}) {
    INFO(hidden);
    CHECK_FALSE(ids.contains(env.at(hidden).value()));
  }
  CHECK(value_of(body, env.at("t/a")) == 100);
  CHECK(value_of(body, env.at("t")) == 100);
  CHECK(value_of(body, tree::kRoot) == 150);
  CHECK(count(body, "revision") == 17);
  CHECK(count(body, "hidden") == 0);
  CHECK(count(body, "hidden_allocated") == 0);
  // The member t/a takes 100 of 150 parts of the box.
  for (const JsonValue& rect : *body.find("rects")->array()) {
    const auto& cells = *rect.array();
    if (cells[0].number()->value != env.at("t").value()) continue;
    const double area = cells[7].number()->value * cells[8].number()->value;
    CHECK(std::abs(area - 400.0 * 300.0 * 100 / 150) < 400.0);
  }
}

TEST_CASE("without set the map does not change, and the set is not read") {
  Env env({"t/a/f1=100", "t/b/f=200"});
  env.backend.add("t/a");
  const Response plain = env.map();
  CHECK(env.map({{"set", "0"}}).body == plain.body);
  CHECK(json(plain).find("set") == nullptr);
  CHECK(env.backend.views == 0);
  CHECK(rect_ids(json(plain)).contains(env.at("t/b").value()));
  CHECK(env.map({{"set", "2"}}).status == 400);
}

TEST_CASE("the map of the set needs delete on") {
  Env env({"t/a/f1=100"});
  env.backend.deletion = false;
  const Response response = env.map({{"set", "1"}});
  CHECK(response.status == 403);
  CHECK(test::error_code(response) == "delete_off");
  CHECK(env.map().status == 200);
}

TEST_CASE("members too small for a rect are counted as hidden") {
  Env env({"t/a/f1=1000", "t/b/f=1", "t/c/f=2", "u/x=500"});
  env.backend.add("t/a");
  env.backend.add("t/b");
  env.backend.add("t/c");
  const JsonValue body = json(env.map({{"set", "1"}, {"w", "40"}, {"h", "30"}, {"min_px", "4"}}));
  const std::set<std::int64_t> ids = rect_ids(body);
  CHECK(ids.contains(env.at("t/a").value()));
  CHECK_FALSE(ids.contains(env.at("t/b").value()));
  CHECK_FALSE(ids.contains(env.at("t/c").value()));
  CHECK_FALSE(ids.contains(env.at("u").value()));
  CHECK(count(body, "hidden") == 2);
  CHECK(count(body, "hidden_allocated") == 3);
}

TEST_CASE("a member that is all kept items has no rect and is hidden") {
  Env env({"t/a/k=100", "t/b/f=50"});
  env.backend.add("t/a", {"t/a/k"});
  env.backend.add("t/b");
  const JsonValue body = json(env.map({{"set", "1"}}));
  CHECK_FALSE(rect_ids(body).contains(env.at("t/a").value()));
  CHECK(count(body, "hidden") == 1);
  CHECK(count(body, "hidden_allocated") == 0);
}

TEST_CASE("the marked map sizes only the branches that go, including their directory blocks") {
  tree::TreeBuilder builder("/r", 4096);
  const auto m = builder.add_dir(tree::kRoot, "m", 4096);
  const auto d = builder.add_dir(m, "d", 4096);
  builder.add_file(d, "keep", 4096, 17);
  builder.add_file(d, "f", 4096, 123);
  builder.add_file(builder.add_dir(m, "e", 4096), "g", 4096, 377);
  Env env(std::move(builder).build());
  env.backend.add("m", {"m/d/keep"});
  const auto cuts = set_cuts(env.backend.set, *env.backend.scan);
  REQUIRE(cuts.size() == 1);
  const auto going = tree::removed_by(*env.backend.scan->tree, cuts.front());
  REQUIRE(going.allocated == 12288);
  const auto body = json(env.map({{"set", "1"}}));
  CHECK(value_of(body, tree::kRoot) == going.allocated);
  CHECK(value_of(body, env.at("m")) == going.allocated);
  CHECK(value_of(body, env.at("m/d")) == 4096);
  CHECK(value_of(body, env.at("m/e")) == 8192);
  for (const JsonValue& rect : *body.find("rects")->array()) {
    const auto& cells = *rect.array();
    if (cells[0].number()->value != env.at("m/d").value()) continue;
    const double area = cells[7].number()->value * cells[8].number()->value;
    CHECK(std::abs(area - 400.0 * 300.0 / 3) < 40.0);
  }
  const auto logical = json(env.map({{"set", "1"}, {"metric", "logical"}}));
  CHECK(value_of(logical, tree::kRoot) == 500);
  CHECK(value_of(logical, env.at("m/d")) == 123);
  const auto files = json(env.map({{"set", "1"}, {"metric", "files"}}));
  CHECK(value_of(files, tree::kRoot) == going.files);
  CHECK(value_of(files, env.at("m/d")) == 1);
  for (const auto* metric : {"allocated", "logical", "files"}) {
    INFO(metric);
    const auto hidden = json(env.map({{"set", "1"}, {"metric", metric}, {"max_rects", "1"}}));
    CHECK(count(hidden, "hidden") == 1);
    CHECK(count(hidden, "hidden_allocated") == going.allocated);
  }
}

TEST_CASE("kept siblings and nested exclusions share the folders that stay") {
  tree::TreeBuilder builder("/r");
  const auto m = builder.add_dir(tree::kRoot, "m", 4096);
  const auto d = builder.add_dir(m, "d", 4096);
  builder.add_file(builder.add_dir(d, "a", 4096), "keep", 50, 50);
  builder.add_file(d, "b", 100, 100);
  const auto c = builder.add_dir(d, "c", 4096);
  builder.add_file(c, "keep", 150, 150);
  SECTION("no branch goes") {
    Env env(std::move(builder).build());
    env.backend.add("m", {"m/d/a", "m/d/b", "m/d/c/keep"});
    const auto body = json(env.map({{"set", "1"}, {"collapse", "1"}}));
    CHECK(value_of(body, tree::kRoot) == 0);
    CHECK(rect_ids(body).size() == 1);
    CHECK(count(body, "hidden") == 1);
    CHECK(count(body, "hidden_allocated") == 0);
  }
  SECTION("each remaining branch counts once") {
    builder.add_file(c, "f", 10, 10);
    builder.add_file(d, "g", 20, 20);
    builder.add_file(m, "h", 40, 40);
    Env env(std::move(builder).build());
    env.backend.add("m", {"m/d/c/keep", "m/d/a/keep", "m/d/b", "m/d/a"});
    const auto body = json(env.map({{"set", "1"}}));
    CHECK(value_of(body, tree::kRoot) == 70);
    CHECK(value_of(body, env.at("m/d")) == 30);
    CHECK(value_of(body, env.at("m/d/c")) == 10);
    CHECK_FALSE(rect_ids(body).contains(env.at("m/d/a").value()));
  }
}

TEST_CASE("the marked map keeps the scan's hard link charges when a name stays") {
  tree::TreeBuilder builder("/r");
  const auto m = builder.add_dir(tree::kRoot, "m", 4096);
  builder.record_hard_link(builder.add_file(m, "a", 8192, 5000), {5, 88}, 5000);
  builder.record_hard_link(builder.add_file(m, "b", 0, 0), {5, 88}, 5000);
  Env env(std::move(builder).build());
  SECTION("charged name goes") {
    env.backend.add("m", {"m/b"});
    CHECK(value_of(json(env.map({{"set", "1"}})), tree::kRoot) == 8192);
    CHECK(value_of(json(env.map({{"set", "1"}, {"metric", "logical"}})), tree::kRoot) == 5000);
  }
  SECTION("uncharged name goes") {
    env.backend.add("m", {"m/a"});
    const auto body = json(env.map({{"set", "1"}}));
    CHECK(value_of(body, tree::kRoot) == 0);
    CHECK(count(body, "hidden") == 1);
    CHECK(count(body, "hidden_allocated") == 0);
    CHECK(value_of(json(env.map({{"set", "1"}, {"metric", "files"}})), tree::kRoot) == 1);
  }
}

TEST_CASE("the map of the set in a chain, by files, of a folder, and gone members") {
  Env env({"p/q/r/a/f1=100", "p/q/r/a/f2=100", "p/q/s=5", "p/q/r/b=7", "z/f=1"});
  env.backend.add("p/q/r/a");
  env.backend.set.members.push_back(SetMember{.path = "/r/gone"});
  // p has one child, so p and q make one chain; s of q is not in the set and has no rect.
  const JsonValue chained = json(env.map({{"set", "1"}, {"collapse", "1"}}));
  const JsonValue* chain = chained.find("chains")->find(std::to_string(env.at("p").value()));
  REQUIRE(chain != nullptr);
  CHECK(chain->array()->size() == 1);
  CHECK(count(chained, "hidden") == 0);
  CHECK_FALSE(rect_ids(chained).contains(env.at("p/q/s").value()));

  const JsonValue files = json(env.map({{"set", "1"}, {"metric", "files"}}));
  CHECK(value_of(files, tree::kRoot) == 2);
  CHECK(value_of(files, env.at("p/q/r/a")) == 2);

  const JsonValue inside =
      json(env.map({{"set", "1"}, {"id", std::to_string(env.at("p/q/r/a/f1").value())}}));
  CHECK(value_of(inside, env.at("p/q/r/a/f1")) == 100);
  const JsonValue beside =
      json(env.map({{"set", "1"}, {"id", std::to_string(env.at("z").value())}}));
  CHECK(value_of(beside, env.at("z")) == 0);
  CHECK(rect_ids(beside).size() == 1);
}

TEST_CASE("kept items can change the order of the blocks") {
  Env env({"t/a/f=40", "t/a/k=90", "t/b/f=50"});
  env.backend.add("t/a", {"t/a/k"});
  env.backend.add("t/b");
  const JsonValue body = json(env.map({{"set", "1"}}));
  std::vector<std::int64_t> order;
  for (const JsonValue& rect : *body.find("rects")->array()) {
    order.push_back(static_cast<std::int64_t>((*rect.array())[0].number()->value));
  }
  const auto first = [&](std::string_view below) {
    return std::ranges::find(order, env.at(below).value()) - order.begin();
  };
  CHECK(first("t/b") < first("t/a"));
  CHECK(value_of(body, env.at("t/a")) == 40);
  CHECK(value_of(body, env.at("t")) == 90);
}

TEST_CASE("the map normalizes exclusions after resolving them in the displayed scan", "[kept]") {
  Env env({"m/inner/f=100", "m/sibling=40", "m/remove=20", "outside=10"});
  env.backend.add("m", {"m/inner/f", "m/sibling", "outside", "m", "m/inner", "m/sibling"});
  auto& member = env.backend.set.members.front();
  member.dir = true;
  SECTION("current ids take precedence over a stale path") {
    member.kept.push_back({.path = "/r/m/remove", .node = NodeRef(999)});
  }
  SECTION("an older view must resolve paths and ignore stale ids") {
    env.backend.set.scan_id = 3;
    member.node = env.at("outside");
    for (auto& item : member.kept) item.node = env.at("m/remove");
    member.kept.push_back({.path = "/r/m/gone", .node = env.at("m/remove")});
  }
  const auto cuts = set_cuts(env.backend.set, *env.backend.scan);
  REQUIRE(cuts.size() == 1);
  CHECK(cuts.front().node == env.at("m"));
  CHECK(cuts.front().kept == std::vector<NodeRef>{env.at("m/sibling"), env.at("m/inner")});
  const auto body = json(env.map({{"set", "1"}}));
  CHECK(value_of(body, tree::kRoot) == 20);
  CHECK(rect_ids(body).contains(env.at("m/remove").value()));
}

TEST_CASE("a view of an older scan: the paths are looked up in this tree") {
  Env env({"t/a/f1=100", "t/b/f=200", "t/c/g=300"});
  env.backend.set = SetView{.scan_id = 3,
                            .revision = 2,
                            .members = {{.path = "/r/t/b", .node = NodeRef(1), .dir = true},
                                        {.path = "/r/t/a", .paused_node = NodeRef(2)},
                                        {.path = "/r/t/c", .node = NodeRef(3), .dir = false}}};
  const JsonValue body = json(env.map({{"set", "1"}}));
  CHECK(rect_ids(body).contains(env.at("t/b").value()));
  CHECK_FALSE(rect_ids(body).contains(env.at("t/a").value()));
  CHECK_FALSE(rect_ids(body).contains(env.at("t/c").value()));
}

}  // namespace
}  // namespace maior::api
