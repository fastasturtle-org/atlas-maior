#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <map>
#include <string>
#include <thread>

#include "rules/entities.h"
#include "rules/matcher.h"
#include "rules/rule_trees.h"
#include "rules/template.h"
#include "rules/toml_read.h"

namespace maior::rules {
namespace {

using test::at;
using test::rule_tree;
using test::user_rules;

std::string group_with(std::string_view rule, std::string_view tail = "") {
  return std::format(R"([group]
id = "g"
title = "G"

[[rule]]
id = "r"
title = "Thing"
path = "/home/me/x/*"
explain = "e"
{}
{})",
                     rule, tail);
}

LoadError error_of(const std::string& text) {
  const auto group = parse_group(text, "bad.toml");
  REQUIRE_FALSE(group);
  return group.error();
}

TEST_CASE("entity is true, false or a table", "[rules][entity]") {
  auto plain = parse_group(group_with("entity = true"), "g.toml");
  REQUIRE(plain);
  CHECK(plain->rules[0].entity.has_value());
  auto off = parse_group(group_with("entity = false"), "g.toml");
  REQUIRE(off);
  CHECK_FALSE(off->rules[0].entity.has_value());
  auto table = parse_group(group_with(R"([rule.entity]
split = "{product:letters}{version:version?}"
name = "{product} {version} · system"
fallback = "{folder} · system"
family = "{product} systems"
unit = "versions")",
                                      R"([lookup.product]
IntelliJIdea = "IntelliJ IDEA")"),
                           "g.toml");
  REQUIRE(table);
  REQUIRE(table->rules[0].entity);
  CHECK(table->rules[0].entity->unit == "versions");
  CHECK(table->lookup.at("product").at("IntelliJIdea") == "IntelliJ IDEA");
  CHECK(error_of(group_with("entity = 3")).key == "entity");
}

TEST_CASE("the entity table refuses what it cannot do", "[rules][entity]") {
  CHECK(error_of(group_with("entity = { colour = \"red\" }")).key == "colour");
  CHECK(error_of(group_with("entity = { name = \"{branch}\" }")).key == "name");
  CHECK(error_of(group_with("entity = { fallback = \"{probe}\" }")).key == "fallback");
  CHECK(error_of(group_with("entity = { probe = \"npm\", file = \"a\" }")).key == "probe");
  CHECK(error_of(group_with("entity = { probe = \"line-file\", file = \"/etc/passwd\" }")).key ==
        "file");
  CHECK(error_of(group_with("entity = { probe = \"line-file\", file = \"..\" }")).key == "file");
  CHECK(error_of(group_with("entity = { probe = \"line-file\" }")).key == "file");
  CHECK(error_of(group_with("entity = { probe = \"json-key\", file = \"m.json\" }")).key ==
        "json_key");
  CHECK(error_of(group_with("entity = { file = \"a\" }")).key == "file");
  CHECK(error_of(group_with("entity = { unit = \"versions\" }")).key == "unit");
  CHECK(error_of(group_with("entity = { split = \"{a:words}\" }")).key == "split");
  CHECK(error_of(group_with("entity = { name = \"{a\" }")).key == "name");
  CHECK(error_of(group_with("probe_file = \"x\"")).key == "probe_file");
  CHECK(error_of(group_with("entity = true\nlabel = \"name\"")).key == "label");
  CHECK(parse_group(group_with("entity = { probe = \"line-file\", file = \"DO_NOT_BUILD_HERE\", "
                               "name = \"B · {probe}\", gone_name = \"{probe} gone\" }"),
                    "g.toml"));
}

TEST_CASE("split takes the parts of a whole name", "[rules][entity]") {
  const auto pieces = parse_split("{product:letters}{version:version?}");
  REQUIRE(pieces);
  const auto idea = split_name(*pieces, "IntelliJIdea2027.1");
  REQUIRE(idea);
  CHECK(idea->at("product") == "IntelliJIdea");
  CHECK(idea->at("version") == "2027.1");
  const auto go = split_name(*pieces, "JetBrainsGo");
  REQUIRE(go);
  CHECK(go->at("version").empty());
  const auto client = split_name(*pieces, "JetBrainsClient271.4368");
  REQUIRE(client);
  CHECK(client->at("version") == "271.4368");
  CHECK_FALSE(split_name(*pieces, "IDEA-U-1234"));
  const auto strict = parse_split("{product:letters}{version:version}");
  CHECK_FALSE(split_name(*strict, "JetBrainsGo"));
  const auto text = parse_split("{a}-{b}");
  const auto ab = split_name(*text, "x-y-z");
  REQUIRE(ab);
  CHECK(ab->at("a") == "x-y");
  CHECK(ab->at("b") == "z");
  const auto many = parse_split("{a}{b}{c}{d}x");
  CHECK_FALSE(split_name(*many, std::string(5000, 'a')));
}

TEST_CASE("a template fills its placeholders and squeezes spaces", "[rules][entity]") {
  const auto pieces = parse_template("{product} {version} · system");
  REQUIRE(pieces);
  CHECK(fill(*pieces, {{"product", "JetBrainsGo"}, {"version", ""}}) == "JetBrainsGo · system");
  CHECK_FALSE(fill(*pieces, {{"product", "x"}}));
  CHECK(last_part("/Users/me/work/ult/wt1/") == "wt1");
  CHECK(last_part("wt1") == "wt1");
}

TEST_CASE("fact texts are cleaned and cut", "[rules][entity]") {
  CHECK(clean_fact("a\x1b[31mb\xff") == "a[31mb\xEF\xBF\xBD");
  CHECK(clean_fact(std::string(5000, 'x')).size() == 200);
  CHECK(clean_fact("ab\xE2\x80\x8F"
                   "c") == "abc");
  CHECK(clean_fact("\xC3\xA9\xC3\xA9", 3) == "\xC3\xA9");
}

TEST_CASE("the JSON scanner finds a top-level string", "[rules][entity]") {
  CHECK(json_string(R"({"root": "/Users/me/work/ult/main", "head": "08ec"})", "root") ==
        "/Users/me/work/ult/main");
  CHECK(json_string(R"({"x": {"root": "/a"}, "list": [1, "]", {"root": 2}], "root": "/b"})",
                    "root") == "/b");
  CHECK(json_string(R"({"root": 5, "root": "/c"})", "root") == "/c");
  // Outside the macro: MSVC reads a raw string with a backslash in a macro argument as a plain one.
  const std::string escaped = R"({"root": "/dé\/e"})";
  CHECK(json_string(escaped, "root") == "/d\xC3\xA9/e");
  CHECK_FALSE(json_string(R"({"root": "/cut)", "root"));
  CHECK_FALSE(json_string(R"(["root", "/x"])", "root"));
  CHECK_FALSE(json_string(R"({"other": "x")", "root"));
  CHECK_FALSE(json_string("", "root"));
}

TEST_CASE("the line probe takes the first line", "[rules][entity]") {
  Entity entity{.probe = Probe::line_file, .file = "f"};
  const ProbeFact fact = read_fact(entity, "  /Users/me/work/wt1 \r\nmore");
  CHECK(fact.state == ProbeState::ready);
  CHECK(fact.text == "/Users/me/work/wt1");
  CHECK(read_fact(entity, "\n/x").state == ProbeState::failed);
}

constexpr std::string_view kIde = R"toml([group]
id = "g"
title = "G"

[lookup.product]
IntelliJIdea = "IntelliJ IDEA"

[[rule]]
id = "system"
title = "IDE system folder"
kind = "folder"
path = ["/home/me/caches/*20??.*", "/home/me/caches/JetBrainsGo"]
explain = "e"
[rule.entity]
split = "{product:letters}{version:version?}"
name = "{product} {version} · system"
fallback = "{folder} · system"

[[rule]]
id = "settings"
title = "IDE settings"
kind = "folder"
path = "/home/me/support/*20??.*"
explain = "e"
[rule.entity]
split = "{product:letters}{version:version}"
name = "{product} {version} · settings"
family = "{product} settings"
unit = "versions"

[[rule]]
id = "toolbox-caches"
title = "Toolbox"
path = "/home/me/caches/Toolbox"
explain = "e"
entity = { key = "toolbox" }

[[rule]]
id = "toolbox-support"
title = "Toolbox"
path = "/home/me/support/Toolbox"
explain = "e"
entity = { key = "toolbox" }

[[rule]]
id = "out"
title = "Output"
name = "out"
explain = "e"
entity = { key = "out" }

[[rule]]
id = "bazel"
title = "Bazel output base"
kind = "folder"
path = "/home/me/caches/bazel/*"
explain = "e"
[rule.entity]
probe = "line-file"
file = "DO_NOT_BUILD_HERE"
name = "Bazel output · {probe}"
gone_name = "Bazel output · {probe} (checkout is gone)"
fallback = "Bazel output base"
)toml";

const NamedPlace& named(const Entities& entities, const tree::Tree& tree, std::string_view below) {
  const NamedPlace* place = entities.find(at(tree, below));
  INFO(below);
  REQUIRE(place != nullptr);
  return *place;
}

TEST_CASE("named places get names, keys and totals", "[rules][entity]") {
  const auto tree = rule_tree("/home/me", {
                                              "caches/IntelliJIdea2027.1/index/a=600",
                                              "caches/FooBar2027.1/a=10",
                                              "caches/JetBrainsGo/a=10",
                                              "caches/Toolbox/backup=500",
                                              "support/Toolbox/apps=300",
                                              "support/IntelliJIdea2026.2/a=20",
                                              "support/IntelliJIdea2026.3/a=20",
                                              "support/IntelliJIdea2027.1/a=20",
                                              "w/out/x/out/f=40",
                                              "w/out/g=60",
                                          });
  const auto index = match(tree, user_rules(kIde));
  REQUIRE(index);
  const auto entities = name_places(*index, tree);
  CHECK(named(*entities, tree, "caches/IntelliJIdea2027.1").name ==
        "IntelliJ IDEA 2027.1 · system");
  CHECK(named(*entities, tree, "caches/FooBar2027.1").name == "FooBar2027.1 · system");
  CHECK(named(*entities, tree, "caches/JetBrainsGo").name == "JetBrainsGo · system");

  const NamedPlace& toolbox = named(*entities, tree, "caches/Toolbox");
  CHECK(toolbox.name == "Toolbox");
  CHECK(entities->thing(toolbox).total == 800);
  CHECK(entities->thing(toolbox).places == 2);
  CHECK(named(*entities, tree, "support/Toolbox").thing == toolbox.thing);

  const NamedPlace& settings = named(*entities, tree, "support/IntelliJIdea2026.2");
  CHECK(entities->thing(settings).family == "IntelliJ IDEA settings");
  CHECK(entities->thing(settings).unit == "versions");
  CHECK(named(*entities, tree, "support/IntelliJIdea2027.1").thing != settings.thing);

  // A place inside another place of the same thing is counted once.
  const NamedPlace& out = named(*entities, tree, "w/out");
  CHECK(entities->thing(out).places == 2);
  CHECK(entities->thing(out).total == 100);
}

TEST_CASE("a probe names a hash-named place, or the fallback does", "[rules][entity]") {
  const auto tree = rule_tree("/home/me", {
                                              "caches/bazel/e7a3bc70/DO_NOT_BUILD_HERE",
                                              "caches/bazel/7390ca68/DO_NOT_BUILD_HERE",
                                              "caches/bazel/00000000/x",
                                              "caches/bazel/11111111/DO_NOT_BUILD_HERE",
                                          });
  const auto index = match(tree, user_rules(kIde));
  REQUIRE(index);
  std::map<std::string, std::string> files{
      {"e7a3bc70", "/home/me/work/ult/wt1\n"},
      {"7390ca68", "/home/me/work/ult/old\n"},
      {"11111111", "/net/host/x\n"},
  };
  std::vector<std::string> checked;
  ProbeIo io{
      .read_head = [&](tree::NodeRef place,
                       std::string_view file) -> std::expected<std::string, std::error_code> {
        CHECK(file == "DO_NOT_BUILD_HERE");
        const auto found = files.find(std::string(tree.name(place)));
        if (found == files.end())
          return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
        return found->second;
      },
      .exists = [&](std::string_view path) -> std::optional<bool> {
        checked.emplace_back(path);
        return path.ends_with("wt1");
      },
  };
  const auto entities = name_places(*index, tree, &io);
  CHECK(entities->probed == 4);
  const NamedPlace& wt1 = named(*entities, tree, "caches/bazel/e7a3bc70");
  CHECK(wt1.name == "Bazel output · wt1");
  CHECK(wt1.fact.exists == true);
  CHECK(named(*entities, tree, "caches/bazel/7390ca68").name ==
        "Bazel output · old (checkout is gone)");
  const NamedPlace& missing = named(*entities, tree, "caches/bazel/00000000");
  CHECK(missing.fact.state == ProbeState::failed);
  CHECK(missing.name == "Bazel output base");
  const NamedPlace& far = named(*entities, tree, "caches/bazel/11111111");
  CHECK(far.name == "Bazel output · x");
  CHECK_FALSE(far.fact.exists.has_value());
  std::ranges::sort(checked);
  CHECK(checked == std::vector<std::string>{"/home/me/work/ult/old", "/home/me/work/ult/wt1"});

  const auto limited = name_places(*index, tree, &io, ProbeLimits{.places = 1});
  CHECK(limited->probed == 1);
  std::size_t skipped = 0;
  for (const NamedPlace& place : limited->places()) {
    if (place.fact.state == ProbeState::skipped) {
      ++skipped;
      CHECK(place.name == "Bazel output base");
    }
  }
  CHECK(skipped == 3);

  const auto none = name_places(*index, tree);
  CHECK(none->probed == 0);
  CHECK(named(*none, tree, "caches/bazel/e7a3bc70").fact.state == ProbeState::skipped);
}

TEST_CASE("a path that cleaning changed is never reported gone", "[rules][entity]") {
  const auto tree = rule_tree(
      "/home/me", {"caches/bazel/a1/DO_NOT_BUILD_HERE", "caches/bazel/b2/DO_NOT_BUILD_HERE",
                   "caches/bazel/c3/DO_NOT_BUILD_HERE"});
  const auto index = match(tree, user_rules(kIde));
  const std::string long_path = "/home/me/" + std::string(300, 'x');
  std::map<std::string, std::string> files{
      {"a1", long_path + "\n"},
      // A zero-width space: cleaning drops it, so the cleaned text names another path.
      {"b2",
       "/home/me/work/wt\xE2\x80\x8B"
       "1\n"},
      // A user rule may read any file: a line that is not a path never reaches the page.
      {"c3", "TOKEN=secret\n"},
  };
  std::vector<std::string> checked;
  ProbeIo io{
      .read_head = [&](tree::NodeRef place,
                       std::string_view) -> std::expected<std::string, std::error_code> {
        return files.at(std::string(tree.name(place)));
      },
      .exists = [&](std::string_view path) -> std::optional<bool> {
        checked.emplace_back(path);
        return false;
      },
  };
  const auto entities = name_places(*index, tree, &io);
  const NamedPlace& cut = named(*entities, tree, "caches/bazel/a1");
  CHECK(cut.fact.text.size() == 200);
  CHECK_FALSE(cut.fact.exists.has_value());
  CHECK(cut.name.find("gone") == std::string::npos);
  const NamedPlace& odd = named(*entities, tree, "caches/bazel/b2");
  CHECK_FALSE(odd.fact.exists.has_value());
  CHECK(odd.name == "Bazel output · wt1");
  const NamedPlace& secret = named(*entities, tree, "caches/bazel/c3");
  CHECK(secret.fact.state == ProbeState::failed);
  CHECK(secret.fact.text.empty());
  CHECK(secret.name == "Bazel output base");
  CHECK(checked.empty());
}

TEST_CASE("a run of probes stops at its time limit and when it is stopped", "[rules][entity]") {
  const auto tree = rule_tree(
      "/home/me", {"caches/bazel/p0/DO_NOT_BUILD_HERE", "caches/bazel/p1/DO_NOT_BUILD_HERE",
                   "caches/bazel/p2/DO_NOT_BUILD_HERE", "caches/bazel/p3/DO_NOT_BUILD_HERE",
                   "caches/bazel/p4/DO_NOT_BUILD_HERE", "caches/bazel/p5/DO_NOT_BUILD_HERE",
                   "caches/bazel/p6/DO_NOT_BUILD_HERE", "caches/bazel/p7/DO_NOT_BUILD_HERE"});
  const auto index = match(tree, user_rules(kIde));
  int reads = 0;
  ProbeIo io{
      .read_head = [&](tree::NodeRef,
                       std::string_view) -> std::expected<std::string, std::error_code> {
        ++reads;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return std::string("/home/me/work/x\n");
      },
      .exists = [](std::string_view) -> std::optional<bool> { return true; },
  };
  const auto entities = name_places(*index, tree, &io);
  // 250 ms: the third read starts before the limit, the fourth does not.
  CHECK(reads <= 3);
  std::size_t skipped = 0;
  for (const NamedPlace& place : entities->places()) {
    if (place.fact.state == ProbeState::skipped) {
      ++skipped;
      CHECK(place.name == "Bazel output base");
    }
  }
  CHECK(skipped == 8 - static_cast<std::size_t>(reads));

  std::stop_source source;
  source.request_stop();
  CHECK(name_places(*index, tree, &io, {}, source.get_token()) == nullptr);
}

TEST_CASE("only the largest named places are named past the limit", "[rules][entity]") {
  const auto tree = rule_tree(
      "/home/me", {"caches/Toolbox/a=50", "support/Toolbox/b=500", "w/out/f=5", "v/out/g=900"});
  const auto index = match(tree, user_rules(kIde));
  const auto entities = name_places(*index, tree, nullptr, ProbeLimits{.named = 2});
  REQUIRE(entities->places().size() == 2);
  CHECK(entities->find(at(tree, "v/out")) != nullptr);
  CHECK(entities->find(at(tree, "support/Toolbox")) != nullptr);
  CHECK(entities->find(at(tree, "w/out")) == nullptr);
}

TEST_CASE("a lookup table that no part of a split uses fails the file", "[rules][entity]") {
  const LoadError error = error_of(group_with(R"([rule.entity]
split = "{product:letters}{version:version}"
name = "{product} {version}")",
                                              R"([lookup.prodcut]
IntelliJIdea = "IntelliJ IDEA")"));
  CHECK(error.key == "prodcut");
}

}  // namespace
}  // namespace maior::rules
