#include <catch2/catch_test_macros.hpp>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "api/api.h"
#include "api/rules_body.h"
#include "rules/entities.h"
#include "rules/matcher.h"
#include "rules/rule_trees.h"
#include "support/json_body.h"
#include "tree/builder.h"
#include "util/json_value.h"

namespace maior::api {
namespace {

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

constexpr std::string_view kRules = R"([group]
id = "g"
title = "Group"

[[rule]]
id = "nm"
title = "Packages"
name = "node_modules"
next_to = ["package.json"]
explain = "Packages of a project."

[[rule]]
id = "cache"
title = "Cache"
name = "cache"
label = "title"
explain = "A cache."

[[rule]]
id = "git"
title = "Git"
name = ".git"
explain = "History."
)";

constexpr std::string_view kNamedRules = R"toml([group]
id = "n"
title = "Named"

[lookup.product]
IntelliJIdea = "IntelliJ IDEA"

[[rule]]
id = "toolbox"
title = "Toolbox"
name = "Toolbox"
explain = "e"
entity = { key = "toolbox" }

[[rule]]
id = "settings"
title = "Settings"
path = "/r/support/*20??.*"
explain = "e"
[rule.entity]
split = "{product:letters}{version:version}"
name = "{product} {version}"
family = "{product} settings"
unit = "versions"

[[rule]]
id = "checkout"
title = "Checkout"
inside = [".marker"]
explain = "e"
entity = { name = "Checkout · {folder}" }

[[rule]]
id = "out"
title = "Output"
name = "out"
explain = "e"
entity = { name = "Output · {parent}" }

[[rule]]
id = "bazel"
title = "Bazel output base"
path = "/r/bazel/*"
explain = "e"
entity = { probe = "line-file", file = "DO_NOT_BUILD_HERE", name = "Bazel · {probe}", gone_name = "Bazel · {probe} (gone)", fallback = "Bazel output base" }
)toml";

class RulesBackend final : public Backend {
 public:
  // The tree and rules of the named places tests.
  void use_named() {
    auto tree = std::make_shared<const tree::Tree>(test::rule_tree(
        "/r", {"caches/Toolbox/b=500", "support/Toolbox/a=300", "support/IntelliJIdea2026.3/o=20",
               "support/IntelliJIdea2027.1/o=30", "w/main/.marker", "w/main/out/x=200",
               "w/main/src/y=50", "bazel/e7a3/DO_NOT_BUILD_HERE=40", "small/x"}));
    scan = std::make_shared<const ReadyScan>(ReadyScan{.id = 2, .tree = tree});
    current.ready = scan;
    RulesState made;
    made.revision = 5;
    made.rules = test::user_rules(kNamedRules, "/home/me");
    made.index = rules::match(*tree, made.rules);
    made.index_scan = 2;
    const rules::ProbeIo io{
        .read_head = [](tree::NodeRef, std::string_view)
            -> std::expected<std::string, std::error_code> { return "/home/me/work/old\n"; },
        .exists = [](std::string_view) -> std::optional<bool> { return false; },
    };
    made.entities = rules::name_places(*made.index, *tree, &io);
    state = std::make_shared<const RulesState>(std::move(made));
  }

  RulesBackend() {
    auto tree = std::make_shared<const tree::Tree>(test::rule_tree(
        "/r",
        {"a/package.json", "a/node_modules/x/package.json", "a/node_modules/x/node_modules/y=500",
         "a/node_modules/z=100", "b/cache/c=30", "c/cache/c=20", "d/cache/c=10", "e/.git/f=7"}));
    scan = std::make_shared<const ReadyScan>(ReadyScan{.id = 2, .tree = tree});
    current.ready = scan;
    RulesState made;
    made.revision = 5;
    made.rules = test::user_rules(kRules, "/home/me");
    made.errors.push_back(rules::LoadError{
        .file = "bad.toml", .line = 7, .column = 1, .key = "kind", .message = "bad kind"});
    made.index = rules::match(*tree, made.rules);
    made.index_scan = 2;
    state = std::make_shared<const RulesState>(std::move(made));
  }

  [[nodiscard]] Status status() const override { return current; }
  [[nodiscard]] std::shared_ptr<const ReadyScan> ready() const override { return current.ready; }
  RescanStart start_rescan() override { return RescanStart::started; }
  bool reveal(const std::string&) override { return true; }
  [[nodiscard]] bool delete_enabled() const override { return current.delete_enabled; }
  [[nodiscard]] std::optional<std::string> protection(std::string_view path) const override {
    if (path == "/r") return "the scanned folder";
    return std::nullopt;
  }
  std::expected<void, DeleteRefusal> start_delete(std::uint64_t, tree::NodeRef,
                                                  std::uint64_t) override {
    return {};
  }
  [[nodiscard]] DeleteProgress delete_progress() const override { return {}; }
  [[nodiscard]] std::expected<SetView, DeleteRefusal> delete_set(bool) const override {
    ++set_reads;
    return set;
  }

  [[nodiscard]] std::shared_ptr<const RulesState> rules_state() const override {
    return with_rules ? state : nullptr;
  }
  std::expected<std::uint64_t, RulesRefusal> set_rule_off(std::string_view rule,
                                                          bool off) override {
    if (rule == "x/none") {
      return std::unexpected(RulesRefusal{.error = RulesError::not_found, .message = "no rule"});
    }
    calls.push_back(std::format("off {} {}", rule, off));
    return 6;
  }
  std::uint64_t reload_rules() override {
    calls.push_back("reload");
    return 10;
  }
  Status current{.state = ScanState::ready, .root_path = "/r", .delete_enabled = true};
  std::shared_ptr<const ReadyScan> scan;
  std::shared_ptr<const RulesState> state;
  // Of no scan: the server looks up the paths in the tree.
  mutable std::size_t set_reads = 0;
  SetView set{.members = {SetMember{.path = "/r/c/cache"}}};
  bool with_rules = true;
  std::vector<std::string> calls;
};

struct Env {
  Env() : api(backend, AccessRules{.token = std::string(kToken), .port = kPort}, {}) {}

  [[nodiscard]] Response call(std::string method, std::string path,
                              std::vector<std::pair<std::string, std::string>> params = {}) const {
    return api.handle(Request{.method = std::move(method),
                              .path = std::move(path),
                              .params = std::move(params),
                              .host = std::format("127.0.0.1:{}", kPort),
                              .token = std::string(kToken)});
  }

  RulesBackend backend;
  Api api;
};

using test::json;

std::string text(const JsonValue& value, std::string_view key) {
  const JsonValue* found = value.find(key);
  REQUIRE(found != nullptr);
  REQUIRE(found->string() != nullptr);
  return *found->string();
}

std::uint64_t number(const JsonValue& value, std::string_view key) {
  const JsonValue* found = value.find(key);
  REQUIRE(found != nullptr);
  REQUIRE(found->number() != nullptr);
  return static_cast<std::uint64_t>(found->number()->value);
}

TEST_CASE("the rules listing has groups, rules, counts and load errors") {
  Env env;
  const Response response = env.call("GET", "/api/v1/rules");
  REQUIRE(response.status == 200);
  const JsonValue body = json(response);
  CHECK(number(body, "revision") == 5);
  CHECK(text(body, "state") == "ready");
  CHECK(*body.find("current")->boolean());
  const auto& groups = *body.find("groups")->array();
  REQUIRE(groups.size() == 1);
  CHECK(text(groups[0], "title") == "Group");
  CHECK(text(groups[0], "source") == "user");
  CHECK_FALSE(*groups[0].find("replaces_builtin")->boolean());
  const auto& rules = *groups[0].find("rules")->array();
  REQUIRE(rules.size() == 3);
  CHECK(text(rules[0], "id") == "g/nm");
  CHECK(text(rules[0], "label") == "auto");
  CHECK(text(rules[1], "label") == "title");
  CHECK(number(rules[0], "places") == 2);
  CHECK(number(rules[0], "allocated") == 610);
  CHECK(number(groups[0], "places") == 6);
  CHECK(number(rules[1], "places") == 3);
  CHECK(number(rules[2], "places") == 1);
  CHECK(body.find("totals") == nullptr);
  CHECK(groups[0].find("levels") == nullptr);
  for (const auto& rule : rules) {
    for (const auto key : {"level", "default_level", "listed", "command", "clean"}) {
      CHECK(rule.find(key) == nullptr);
    }
  }
  CHECK(env.call("GET", "/api/v1/rules/groups").body == response.body);
  const auto& errors = *body.find("errors")->array();
  REQUIRE(errors.size() == 1);
  CHECK(text(errors[0], "file") == "bad.toml");
  CHECK(number(errors[0], "line") == 7);
  CHECK(body.find("not_suggested") == nullptr);
}

TEST_CASE("the rules listing of a folder counts only what is inside it") {
  Env env;
  const tree::Tree& tree = *env.backend.scan->tree;
  const JsonValue whole = json(env.call("GET", "/api/v1/rules"));
  CHECK(number(*whole.find("folder"), "id") == 0);
  CHECK(text(*whole.find("folder"), "path") == "/r");
  const auto a = std::to_string(test::at(tree, "a").value());
  const Response response = env.call("GET", "/api/v1/rules", {{"id", a}, {"scan", "2"}});
  REQUIRE(response.status == 200);
  const JsonValue body = json(response);
  CHECK(text(*body.find("folder"), "path") == "/r/a");
  const auto& group = (*body.find("groups")->array())[0];
  const auto& rules = *group.find("rules")->array();
  CHECK(number(rules[0], "places") == 2);
  CHECK(number(rules[1], "places") == 0);
  CHECK(number(group, "places") == 2);
  const auto b = std::to_string(test::at(tree, "b").value());
  const JsonValue in_b = json(env.call("GET", "/api/v1/rules", {{"id", b}}));
  CHECK(number((*in_b.find("groups")->array())[0], "places") == 1);
  CHECK(number((*(*in_b.find("groups")->array())[0].find("rules")->array())[1], "places") == 1);
  // A place is in its own folder.
  const auto cache = std::to_string(test::at(tree, "b/cache").value());
  const auto in_cache = json(env.call("GET", "/api/v1/rules/groups", {{"id", cache}}));
  CHECK(number((*in_cache.find("groups")->array())[0], "places") == 1);
  CHECK(env.call("GET", "/api/v1/rules", {{"id", "999"}}).status == 404);
  CHECK(env.call("GET", "/api/v1/rules", {{"id", a}, {"scan", "1"}}).status == 409);
  CHECK(env.call("GET", "/api/v1/rules", {{"id", "x"}}).status == 400);
}

TEST_CASE("places of a folder are the places at or inside it") {
  Env env;
  const tree::Tree& tree = *env.backend.scan->tree;
  const auto c = std::to_string(test::at(tree, "c").value());
  const JsonValue body = json(env.call("GET", "/api/v1/rules/places", {{"id", c}}));
  CHECK(text(*body.find("folder"), "path") == "/r/c");
  CHECK(number(body, "total") == 1);
  CHECK(text((*body.find("items")->array())[0], "path") == "/r/c/cache");
  const auto inner = std::to_string(test::at(tree, "a/node_modules/x").value());
  CHECK(number(json(env.call("GET", "/api/v1/rules/places", {{"id", inner}})), "total") == 1);
  CHECK(env.call("GET", "/api/v1/rules/places", {{"id", "999"}}).status == 404);
}

TEST_CASE("places are paged by size, include nested matches and never read marks") {
  Env env;
  const auto page =
      env.call("GET", "/api/v1/rules/places", {{"scan", "2"}, {"group", "g"}, {"limit", "2"}});
  REQUIRE(page.status == 200);
  const JsonValue body = json(page);
  CHECK(number(body, "total") == 6);
  CHECK(number(body, "offset") == 0);
  CHECK(body.find("totals") == nullptr);
  const auto& items = *body.find("items")->array();
  REQUIRE(items.size() == 2);
  CHECK(text(items[0], "path") == "/r/a/node_modules");
  CHECK(text(items[1], "path") == "/r/a/node_modules/x/node_modules");
  CHECK(text(items[1], "name") == "node_modules");
  CHECK(number(items[1], "allocated") == 500);
  CHECK(text(*items[0].find("rule"), "title") == "Packages");
  CHECK(text(*items[0].find("rule"), "source") == "user");
  for (const auto name : {"marked", "in_set", "suggest", "protected"}) {
    CHECK(items[0].find(name) == nullptr);
  }
  const auto more = json(env.call("GET", "/api/v1/rules/places", {{"offset", "2"}}));
  REQUIRE(more.find("items")->array()->size() == 4);
  CHECK(text(more.find("items")->array()->front(), "path") == "/r/b/cache");
  CHECK(number(json(env.call("GET", "/api/v1/rules/places", {{"group", "missing"}})), "total") ==
        0);
  CHECK(env.call("GET", "/api/v1/rules/places", {{"limit", "1001"}}).status == 400);
  CHECK(env.call("GET", "/api/v1/rules/places", {{"scan", "1"}}).status == 409);
  CHECK(env.call("GET", "/api/v1/rules/places", {{"level", "safe"}}).status == 400);
  env.backend.set.members.clear();
  env.backend.current.delete_enabled = false;
  CHECK(env.call("GET", "/api/v1/rules/places", {{"scan", "2"}, {"group", "g"}, {"limit", "2"}})
            .body == page.body);
  CHECK(env.backend.set_reads == 0);
}

TEST_CASE("each member of the set has the rule of its own place, or null") {
  Env env;
  const tree::Tree& tree = *env.backend.scan->tree;
  env.backend.set =
      SetView{.scan_id = 2,
              .members = {SetMember{.path = "/r/c/cache", .node = test::at(tree, "c/cache")},
                          SetMember{.path = "/r/b", .node = test::at(tree, "b")},
                          SetMember{.path = "/r/gone"}}};
  const auto members = [&] {
    const JsonValue body = json(env.call("GET", "/api/v1/set"));
    return *body.find("members")->array();
  };
  {
    const auto list = members();
    REQUIRE(list.size() == 3);
    const JsonValue& rule = *list[0].find("rule");
    CHECK(text(rule, "id") == "g/cache");
    CHECK(text(rule, "title") == "Cache");
    CHECK(rule.find("level") == nullptr);
    CHECK(list[1].find("rule")->is_null());
    CHECK(list[2].find("rule")->is_null());
  }
  // While a new match runs the last result of the same tree counts.
  RulesState matching = *env.backend.state;
  matching.phase = RulesPhase::matching;
  matching.rules = test::user_rules(kRules, "/home/me");
  env.backend.state = std::make_shared<const RulesState>(matching);
  CHECK(text(*members()[0].find("rule"), "id") == "g/cache");
  // A result of another tree, or no rules: null.
  matching.index_scan = 1;
  env.backend.state = std::make_shared<const RulesState>(matching);
  CHECK(members()[0].find("rule")->is_null());
  env.backend.with_rules = false;
  CHECK(members()[0].find("rule")->is_null());
}

TEST_CASE("places wait for the match of the current scan") {
  Env env;
  auto newer =
      std::make_shared<const ReadyScan>(ReadyScan{.id = 3, .tree = env.backend.scan->tree});
  env.backend.current.ready = newer;
  const Response response = env.call("GET", "/api/v1/rules/places");
  CHECK(response.status == 409);
  CHECK(text(json(response), "error") == "rules_pending");
  CHECK_FALSE(*json(env.call("GET", "/api/v1/rules")).find("current")->boolean());
}

TEST_CASE("a node has its rule and nearest matched ancestor") {
  Env env;
  const tree::Tree& tree = *env.backend.scan->tree;
  const auto id = [&](std::string_view below) {
    return std::to_string(test::at(tree, below).value());
  };
  const JsonValue inner =
      json(env.call("GET", "/api/v1/node", {{"id", id("a/node_modules/x/node_modules")}}));
  CHECK(text(inner, "rules_state") == "ready");
  CHECK(text(*inner.find("rule"), "id") == "g/nm");
  CHECK(text(*inner.find("rule"), "explain") == "Packages of a project.");
  // The rules of this backend come from a user file.
  CHECK(text(*inner.find("rule"), "source") == "user");
  CHECK(text(*inner.find("rule"), "file") == "test.toml");
  CHECK(number(*inner.find("inside"), "id") == test::at(tree, "a/node_modules").value());
  CHECK(inner.find("outer") == nullptr);

  const JsonValue file = json(env.call("GET", "/api/v1/node", {{"id", id("e/.git/f")}}));
  CHECK(file.find("rule")->is_null());
  CHECK(text(*file.find("inside"), "rule") == "g/git");
  CHECK(file.find("suggest") == nullptr);
  CHECK(file.find("marked") == nullptr);
}

// The places of a node: path, rule and allocated of each, outermost first.
std::vector<std::string> node_places(const tree::Tree& tree, const JsonValue& body) {
  std::vector<std::string> found;
  for (const JsonValue& place : *body.find("places")->array()) {
    found.push_back(std::format(
        "{} {} {} {} {}", tree.path(tree::NodeRef(static_cast<std::uint32_t>(number(place, "id")))),
        text(place, "rule"), text(place, "label"), number(place, "allocated"),
        number(place, "files")));
  }
  return found;
}

TEST_CASE("a rule without a title of its own says so next to the title it takes") {
  const auto title = [](const rules::Rule& rule) {
    JsonWriter w(JsonWriter::Style::compact);
    w.begin_object();
    write_rule_title(w, rule);
    w.end_object();
    return w.text();
  };
  CHECK(title(rules::Rule{.title = "Git"}) == R"({"title":"Git"})");
  CHECK(title(rules::Rule{.title = "App caches (per user)", .untitled = true}) ==
        R"j({"title":"App caches (per user)","untitled":true})j");
}

TEST_CASE("a node has the places at and above it, outermost first") {
  Env env;
  const tree::Tree& tree = *env.backend.scan->tree;
  const auto node = [&](std::string_view below) {
    return json(
        env.call("GET", "/api/v1/node", {{"id", std::to_string(test::at(tree, below).value())}}));
  };
  CHECK(node_places(tree, node("a/node_modules/x/node_modules/y")) ==
        std::vector<std::string>{"/r/a/node_modules g/nm auto 610 3",
                                 "/r/a/node_modules/x/node_modules g/nm auto 500 1"});
  // The place itself is the last one.
  CHECK(node_places(tree, node("b/cache")) ==
        std::vector<std::string>{"/r/b/cache g/cache title 30 1"});
  CHECK(node_places(tree, node("a")).empty());
  const JsonValue place = (*node("e/.git/f").find("places")->array())[0];
  CHECK(text(place, "title") == "Git");
  CHECK(place.find("level") == nullptr);
  const JsonValue resolved = json(env.call("GET", "/api/v1/resolve", {{"path", "/r/b/cache/c"}}));
  CHECK(node_places(tree, resolved) == std::vector<std::string>{"/r/b/cache g/cache title 30 1"});

  // Before the first match of the tree the list is empty.
  env.backend.current.ready =
      std::make_shared<const ReadyScan>(ReadyScan{.id = 3, .tree = env.backend.scan->tree});
  CHECK(node("b/cache").find("places")->array()->empty());
  env.backend.with_rules = false;
  CHECK(node("b/cache").find("places")->array()->empty());
}

TEST_CASE("only reload and the off switch change rules and neither needs deletion") {
  Env env;
  env.backend.current.delete_enabled = false;
  CHECK(env.call("POST", "/api/v1/rules/rule", {{"rule", "g/nm"}, {"off", "1"}}).status == 200);
  CHECK(env.call("POST", "/api/v1/rules/rule", {{"rule", "x/none"}, {"off", "1"}}).status == 404);
  CHECK(env.call("POST", "/api/v1/rules/rule", {{"rule", "g/nm"}, {"off", "2"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/rules/reload").status == 200);
  CHECK(env.backend.calls == std::vector<std::string>{"off g/nm true", "reload"});
  CHECK(env.backend.set_reads == 0);
}

TEST_CASE("retired rule actions have no route with or without delete") {
  Env env;
  for (bool enabled : {false, true}) {
    env.backend.current.delete_enabled = enabled;
    for (const auto suffix : {"level", "no-suggest", "suggest", "all-safe"}) {
      const auto response =
          env.call("POST", std::string("/api/v1/rules/") + suffix,
                   {{"rule", "g/nm"}, {"scan", "2"}, {"id", "0"}, {"revision", "0"}});
      CHECK(response.status == 404);
      CHECK(test::error_code(response) == "not_found");
    }
  }
  CHECK(env.backend.calls.empty());
  CHECK(env.backend.set_reads == 0);
  CHECK(env.backend.set.members.size() == 1);
}

TEST_CASE("unknown rules routes get 404; a server without rules says so") {
  Env env;
  for (const std::string path :
       {"/api/v1/rules/", "/api/v1/rules/run", "/api/v1/rule", "/api/v1/rules/places/1"}) {
    INFO(path);
    CHECK(env.call("POST", path).status == 404);
    CHECK(env.call("GET", path).status == 404);
  }
  CHECK(env.call("POST", "/api/v1/rules").status == 405);
  env.backend.with_rules = false;
  const Response none = env.call("GET", "/api/v1/rules");
  CHECK(none.status == 404);
  CHECK(text(json(none), "error") == "no_rules");
  CHECK(env.backend.calls.empty());
}

const std::vector<std::pair<std::string, std::string>> kMap{
    {"id", "0"}, {"w", "400"}, {"h", "300"}, {"min_px", "0"}};

TEST_CASE("a treemap without rules is as before") {
  Env env;
  const JsonValue body = json(env.call("GET", "/api/v1/treemap", kMap));
  CHECK(body.find("rules") == nullptr);
  for (const JsonValue& rect : *body.find("rects")->array()) CHECK(rect.array()->size() == 10);
  CHECK(json(env.call("GET", "/api/v1/breakdown", {{"id", "0"}})).find("rules") == nullptr);
}

std::vector<std::pair<std::string, std::string>> with_places(
    std::vector<std::pair<std::string, std::string>> params) {
  params.emplace_back("places", "1");
  return params;
}

// The places of a treemap: path → rule id, from `places` and `place_rules`.
std::map<std::string, std::string> map_places(const tree::Tree& tree, const JsonValue& body) {
  const auto& rules = *body.find("place_rules")->array();
  std::map<std::string, std::string> found;
  for (const JsonMember& place : *body.find("places")->object()) {
    const auto slot = static_cast<std::size_t>(*place.value.number()->count);
    REQUIRE(slot < rules.size());
    found[tree.path(tree::NodeRef(static_cast<std::uint32_t>(std::stoul(place.key))))] =
        text(rules[slot], "rule");
  }
  return found;
}

TEST_CASE("a treemap with places=1 maps each place on the map to its rule") {
  Env env;
  const tree::Tree& tree = *env.backend.scan->tree;
  const JsonValue body = json(env.call("GET", "/api/v1/treemap", with_places(kMap)));
  CHECK(text(*body.find("rules"), "state") == "ready");
  CHECK(number(*body.find("rules"), "revision") == 5);
  for (const JsonValue& rect : *body.find("rects")->array()) CHECK(rect.array()->size() == 10);
  CHECK(map_places(tree, body) == std::map<std::string, std::string>{
                                      {"/r/a/node_modules", "g/nm"},
                                      {"/r/a/node_modules/x/node_modules", "g/nm"},
                                      {"/r/b/cache", "g/cache"},
                                      {"/r/c/cache", "g/cache"},
                                      {"/r/d/cache", "g/cache"},
                                      {"/r/e/.git", "g/git"},
                                  });
  const auto& rules = *body.find("place_rules")->array();
  REQUIRE(rules.size() == 3);
  CHECK(text(rules[0], "title") == "Packages");
  CHECK(rules[0].find("level") == nullptr);
  CHECK(text(rules[0], "label") == "auto");

  // A chain member that is a place is in the map too.
  const auto e = std::to_string(test::at(tree, "e").value());
  const Response chain =
      env.call("GET", "/api/v1/treemap",
               {{"id", e}, {"w", "100"}, {"h", "100"}, {"collapse", "1"}, {"places", "1"}});
  const std::string git = std::to_string(test::at(tree, "e/.git").value());
  CHECK(
      chain.body ==
      std::format(
          R"json({{"scan_id":2,"id":{0},"w":100,"h":100,"truncated":false,"rects":[[{0},-1,0,1,-1,0,0,100,100,-1],[{2},{0},2,0,9,0,0,100,100,-1]],"labels":{{}},"values":{{}},"chains":{{"{0}":[{1}]}},"rules":{{"state":"ready","revision":5}},"places":{{"{1}":0}},"place_rules":[{{"rule":"g/git","title":"Git","label":"auto"}}]}})json",
          e, git, test::at(tree, "e/.git/f").value()));
}

TEST_CASE("a treemap without places=1 has no places") {
  Env env;
  {
    const JsonValue body = json(env.call("GET", "/api/v1/treemap", kMap));
    CHECK(body.find("places") == nullptr);
    CHECK(body.find("place_rules") == nullptr);
  }
  CHECK(env.call("GET", "/api/v1/treemap", {{"id", "0"}, {"w", "9"}, {"h", "9"}, {"places", "2"}})
            .status == 400);
  // Before the first match of the tree: none yet.
  env.backend.current.ready =
      std::make_shared<const ReadyScan>(ReadyScan{.id = 3, .tree = env.backend.scan->tree});
  const JsonValue early = json(env.call("GET", "/api/v1/treemap", with_places(kMap)));
  CHECK(text(*early.find("rules"), "state") == "matching");
  CHECK(early.find("places")->object()->empty());
  CHECK(early.find("place_rules")->array()->empty());
}

TEST_CASE("while new rules match, names come from the last result of the same tree") {
  Env env;
  RulesState changed = *env.backend.state;
  changed.rules = test::user_rules(kRules, "/home/me");
  changed.revision = 6;
  changed.phase = RulesPhase::matching;
  env.backend.state = std::make_shared<const RulesState>(std::move(changed));
  const JsonValue map = json(env.call("GET", "/api/v1/treemap", with_places(kMap)));
  CHECK(text(*map.find("rules"), "state") == "matching");
  CHECK(number(*map.find("rules"), "revision") == 6);
  CHECK(map_places(*env.backend.scan->tree, map).at("/r/b/cache") == "g/cache");
}

TEST_CASE("places on a server without rules says so") {
  Env env;
  env.backend.with_rules = false;
  const Response places = env.call("GET", "/api/v1/treemap", with_places(kMap));
  CHECK(places.status == 404);
  CHECK(text(json(places), "error") == "no_rules");
  CHECK(env.call("GET", "/api/v1/treemap", kMap).status == 200);
}

}  // namespace
}  // namespace maior::api

namespace maior::api {
namespace {

std::string id_of(const tree::Tree& tree, std::string_view below) {
  return std::to_string(test::at(tree, below).value());
}

TEST_CASE("a treemap with entities=1 names the named places on the map") {
  Env env;
  env.backend.use_named();
  const tree::Tree& tree = *env.backend.scan->tree;
  const auto map = [&](std::string_view below, bool entities) {
    std::vector<std::pair<std::string, std::string>> params{
        {"id", id_of(tree, below)}, {"w", "400"}, {"h", "300"}, {"places", "1"}};
    if (entities) params.emplace_back("entities", "1");
    return env.call("GET", "/api/v1/treemap", params);
  };
  const JsonValue body = json(map("caches", true));
  const JsonValue& toolbox = *body.find("entities")->find(id_of(tree, "caches/Toolbox"));
  CHECK(text(toolbox, "name") == "Toolbox");
  CHECK(text(toolbox, "key") == "toolbox");
  CHECK(number(toolbox, "total") == 800);
  CHECK(number(toolbox, "places") == 2);
  CHECK(toolbox.find("family") == nullptr);
  CHECK(toolbox.find("probe") == nullptr);

  const JsonValue support = json(map("support", true));
  const JsonValue& settings =
      *support.find("entities")->find(id_of(tree, "support/IntelliJIdea2026.3"));
  CHECK(text(settings, "name") == "IntelliJ IDEA 2026.3");
  CHECK(text(settings, "family") == "IntelliJ IDEA settings");
  CHECK(text(settings, "unit") == "versions");

  // Without entities=1 the body is as before.
  const Response plain = map("caches", false);
  CHECK(json(plain).find("entities") == nullptr);
  std::string with = map("caches", true).body;
  const std::size_t cut = with.find(",\"entities\":");
  REQUIRE(cut != std::string::npos);
  with.erase(cut, with.size() - 1 - cut);
  CHECK(with == plain.body);

  // Before the first match of the tree: none yet.
  env.backend.current.ready =
      std::make_shared<const ReadyScan>(ReadyScan{.id = 3, .tree = env.backend.scan->tree});
  CHECK(json(map("caches", true)).find("entities")->object()->empty());
}

TEST_CASE("places keep the real name alongside an entity caption") {
  Env env;
  env.backend.use_named();
  const auto response = env.call("GET", "/api/v1/rules/places", {{"group", "n"}});
  REQUIRE(response.status == 200);
  const auto body = json(response);
  bool found = false;
  for (const auto& place : *body.find("items")->array()) {
    if (text(place, "path") != "/r/support/IntelliJIdea2027.1") continue;
    found = true;
    CHECK(text(place, "name") == "IntelliJIdea2027.1");
    REQUIRE(place.find("entity"));
    CHECK(text(*place.find("entity"), "name") == "IntelliJ IDEA 2027.1");
    CHECK(text(*place.find("rule"), "label") == "auto");
  }
  CHECK(found);
}

TEST_CASE("a node gives the named place of each place with its probe fact") {
  Env env;
  env.backend.use_named();
  const tree::Tree& tree = *env.backend.scan->tree;
  const JsonValue body =
      json(env.call("GET", "/api/v1/node", {{"id", id_of(tree, "bazel/e7a3/DO_NOT_BUILD_HERE")}}));
  const auto& places = *body.find("places")->array();
  REQUIRE(places.size() == 1);
  const JsonValue& entity = *places[0].find("entity");
  CHECK(text(entity, "name") == "Bazel · old (gone)");
  const JsonValue& probe = *entity.find("probe");
  CHECK(text(probe, "kind") == "line-file");
  CHECK(text(probe, "state") == "ready");
  CHECK(text(probe, "text") == "/home/me/work/old");
  CHECK_FALSE(*probe.find("exists")->boolean());
  const JsonValue out =
      json(env.call("GET", "/api/v1/node", {{"id", id_of(tree, "w/main/out/x")}}));
  const auto& chain = *out.find("places")->array();
  REQUIRE(chain.size() == 2);
  CHECK(text(*chain[0].find("entity"), "name") == "Checkout · main");
  CHECK(text(*chain[1].find("entity"), "name") == "Output · main");
  CHECK(chain[1].find("entity")->find("probe")->is_null());

  const JsonValue rules = json(env.call("GET", "/api/v1/rules"));
  bool seen = false;
  for (const JsonValue& group : *rules.find("groups")->array()) {
    for (const JsonValue& rule : *group.find("rules")->array()) {
      if (text(rule, "id") == "n/bazel") {
        seen = true;
        CHECK(*rule.find("entity")->boolean());
        CHECK(text(rule, "probe") == "line-file");
      }
      if (text(rule, "id") == "n/toolbox") CHECK(rule.find("probe")->is_null());
    }
  }
  CHECK(seen);
}

TEST_CASE("a tree with a great many named places names only the largest") {
  tree::TreeBuilder builder("/r");
  for (int i = 0; i < 6000; ++i) {
    const tree::NodeRef project = builder.add_dir(tree::kRoot, std::format("p{}", i), 0);
    const tree::NodeRef out = builder.add_dir(project, "out", 0);
    builder.add_file(out, "x", 4096 * static_cast<std::uint64_t>(i + 1), 1);
  }
  const auto shared = std::make_shared<const tree::Tree>(std::move(builder).build());
  const tree::Tree& tree = *shared;
  const auto index = rules::match(tree, test::user_rules(kNamedRules, "/home/me"));
  const auto entities = rules::name_places(*index, tree);
  CHECK(entities->places().size() == 5000);
}

}  // namespace
}  // namespace maior::api
