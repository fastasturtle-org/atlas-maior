#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>
#include <utility>

#include "rules/catalog.h"
#include "rules/settings.h"
#include "rules/toml_read.h"

namespace maior::rules {
namespace {

using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kGroup = R"(
[group]
id = "mine"
title = "Mine"
description = "My rules"

[[rule]]
id = "logs"
title = "Logs"
kind = "file"
name = ["*.log", "trace.txt"]
explain = "Old logs."

[[rule]]
id = "out"
title = "Out"
path = "~/work/*/out"
next_to = ["build.gradle*"]
ancestor_has = [".idea"]
explain = "Build output."
)";

TEST_CASE("a group file loads with its rules and conditions", "[rules]") {
  const auto group = parse_group(kGroup, "mine.toml");
  REQUIRE(group);
  CHECK(group->id == "mine");
  CHECK(group->title == "Mine");
  CHECK(group->file == "mine.toml");
  REQUIRE(group->rules.size() == 2);
  const Rule& logs = group->rules[0];
  CHECK(logs.kind == Kind::file);
  CHECK(logs.names == std::vector<std::string>{"*.log", "trace.txt"});
  const Rule& out = group->rules[1];
  CHECK(out.paths == std::vector<std::string>{"~/work/*/out"});
  REQUIRE(out.conditions.size() == 2);
  CHECK(out.conditions[0].key == "next_to");
  CHECK(out.conditions[1].key == "ancestor_has");
}

LoadError error_of(std::string_view text) {
  const auto group = parse_group(text, "bad.toml");
  REQUIRE_FALSE(group);
  return group.error();
}

TEST_CASE("a bad kind names the file, the line and the key", "[rules]") {
  const LoadError error = error_of(R"([group]
id = "g"
title = "G"

[[rule]]
id = "r"
title = "R"
kind = "big"
name = "x"
explain = "e"
)");
  CHECK(error.file == "bad.toml");
  CHECK(error.line == 8);
  CHECK(error.key == "kind");
  CHECK_THAT(error.message, ContainsSubstring("folder"));
}

TEST_CASE("the tab label of a rule is auto unless the rule names one", "[rules]") {
  const auto rule = [](std::string_view body) {
    return std::string(
               "[group]\nid = \"g\"\ntitle = \"G\"\n[[rule]]\nid = \"r\"\ntitle = \"R\"\n"
               "explain = \"e\"\nname = \"x\"\n") +
           std::string(body);
  };
  const auto plain = parse_group(rule(""), "ok.toml");
  REQUIRE(plain);
  CHECK(plain->rules[0].label == Label::automatic);
  for (const auto& [text, label] :
       {std::pair{"auto", Label::automatic}, std::pair{"name", Label::name},
        std::pair{"title", Label::title}, std::pair{"both", Label::both}}) {
    const auto group = parse_group(rule(std::format("label = \"{}\"\n", text)), "ok.toml");
    REQUIRE(group);
    CHECK(group->rules[0].label == label);
    CHECK(label_name(label) == text);
  }
  const LoadError error = error_of(rule("label = \"hash\"\n"));
  CHECK(error.key == "label");
  CHECK(error.line == 9);
  CHECK_THAT(error.message, ContainsSubstring("hash"));
  CHECK(error_of(rule("label = 1\n")).key == "label");
}

TEST_CASE("a rule without a title takes the title of a rule of its file for lists", "[rules]") {
  const auto file = [](std::string_view untitled) {
    return std::format(
        "[group]\nid = \"g\"\ntitle = \"G\"\n[[rule]]\nid = \"caches\"\ntitle = \"App caches\"\n"
        "explain = \"e\"\npath = \"~/Library/Caches\"\n[[rule]]\nid = \"app\"\n"
        "explain = \"e\"\npath = \"~/Library/Caches/*\"\n{}",
        untitled);
  };
  const auto group = parse_group(file("title_from = \"caches\"\n"), "ok.toml");
  REQUIRE(group);
  CHECK_FALSE(group->rules[0].untitled);
  CHECK(group->rules[1].untitled);
  CHECK(group->rules[1].title == "App caches");
  CHECK(group->rules[1].title_from == "caches");
  // A title that the cleaning empties counts as none.
  const auto blank = parse_group(file("title = \"\\u200B\"\ntitle_from = \"caches\"\n"), "ok.toml");
  REQUIRE(blank);
  CHECK(blank->rules[1].untitled);

  const LoadError none = error_of(file(""));
  CHECK(none.key == "title");
  CHECK(none.line == 9);
  CHECK_THAT(none.message, ContainsSubstring("title_from"));
  const LoadError unknown = error_of(file("title_from = \"nope\"\n"));
  CHECK(unknown.key == "title_from");
  CHECK(unknown.line == 13);
  CHECK_THAT(unknown.message, ContainsSubstring("nope"));
  CHECK(error_of(file("title_from = \"app\"\n")).key == "title_from");
  CHECK(error_of(file("title = \"A\"\ntitle_from = \"caches\"\n")).key == "title_from");
  CHECK(error_of(file("title_from = \"caches\"\nlabel = \"both\"\n")).key == "label");
  CHECK(parse_group(file("title_from = \"caches\"\nlabel = \"name\"\n"), "ok.toml"));
  // A named place needs a name: an untitled rule cannot lend it its title.
  CHECK(error_of(file("title_from = \"caches\"\nentity = true\n")).key == "entity");
  CHECK(parse_group(file("title_from = \"caches\"\nentity = { name = \"App {folder}\" }\n"),
                    "ok.toml"));
}

TEST_CASE("an unknown key fails the file", "[rules]") {
  const LoadError error = error_of(R"([group]
id = "g"
title = "G"
[[rule]]
id = "r"
title = "R"
kind = "folder"
pth = "/x"
name = "x"
explain = "e"
)");
  CHECK(error.key == "pth");
  CHECK(error.line == 8);
  CHECK_THAT(error.message, ContainsSubstring("pth"));
}

TEST_CASE("a typo of a required key reports the typo, not the missing key", "[rules]") {
  const LoadError rule = error_of(R"([group]
id = "g"
title = "G"

[[rule]]
id = "r"
title = "R"
expalin = "x"
name = "foo"
)");
  CHECK(rule.key == "expalin");
  CHECK(rule.line == 8);
  CHECK(rule.message == "unknown key 'expalin' in a rule");

  const LoadError group = error_of(R"([group]
id = "g"
titel = "G"
)");
  CHECK(group.key == "titel");
  CHECK(group.line == 3);
}

TEST_CASE("a TOML syntax error has its line", "[rules]") {
  const LoadError error = error_of("[group]\nid = \"g\"\ntitle = \n");
  CHECK(error.line == 3);
  CHECK_FALSE(error.message.empty());
}

TEST_CASE("bad values of rules are refused", "[rules]") {
  const auto rule = [](std::string_view body) {
    return std::string(
               "[group]\nid = \"g\"\ntitle = \"G\"\n[[rule]]\nid = \"r\"\ntitle = \"R\"\n"
               "explain = \"e\"\n") +
           std::string(body);
  };
  CHECK_THAT(error_of(rule("kind = \"file\"\n")).message, ContainsSubstring("'name'"));
  CHECK_THAT(error_of(rule("name = \"a/b\"\n")).message, ContainsSubstring("'/'"));
  CHECK_THAT(error_of(rule("path = \"rel/x\"\n")).message, ContainsSubstring("path"));
  CHECK_THAT(error_of(rule("name = \"x\"\nkind = \"dir\"\n")).message, ContainsSubstring("kind"));
  CHECK_THAT(error_of(rule("name = \"x\"\nancestor_has = [\"*.iml\"]\n")).message,
             ContainsSubstring("exact"));
  CHECK_THAT(error_of(rule("name = \"x\"\nancestor_path = [\"/a\"]\n")).message,
             ContainsSubstring("string"));
  CHECK_THAT(error_of(rule("name = \"x\"\ninside = []\n")).message, ContainsSubstring("empty"));
  CHECK(error_of("[group]\nid = \"G!\"\ntitle = \"G\"\n").key == "id");
  CHECK_THAT(error_of(rule("name = \"x\"\n") +
                      "[[rule]]\nid = \"r\"\ntitle = \"R\"\nexplain = \"e\"\nname = \"y\"\n")
                 .message,
             ContainsSubstring("twice"));
  CHECK(parse_group(rule("inside = [\"CMakeCache.txt\"]\n"), "ok.toml"));
  CHECK_THAT(error_of(rule("inside = [\"*.txt\"]\n")).message, ContainsSubstring("inside"));
  CHECK(parse_group(rule("inside = [\".git\"]\nfolder_holds = [\".git/HEAD\"]\n"), "ok.toml"));
  for (const std::string_view value : {".git", ".git/", "/HEAD", ".git/*", "a/b/c", "../HEAD"}) {
    const LoadError error =
        error_of(rule(std::format("inside = [\".git\"]\nfolder_holds = [\"{}\"]\n", value)));
    CHECK(error.key == "folder_holds");
  }
}

TEST_CASE("invisible and control characters leave the texts of a rule", "[rules]") {
  const auto group = parse_group(
      "[group]\nid = \"g\"\ntitle = \"G\\u200B\"\n[[rule]]\nid = \"r\"\n"
      "title = \"Ca\\u00ADche\\u202E\"\nname = \"x\"\n"
      "explain = \"\"\"Line one\nline\\ttwo\\u2066.\"\"\"\n",
      "g.toml");
  REQUIRE(group);
  CHECK(group->title == "G");
  const Rule& rule = group->rules.at(0);
  CHECK(rule.title == "Cache");
  CHECK(rule.explain == "Line one line two.");
}

TEST_CASE("a broken user file is skipped and the others load", "[rules]") {
  const std::vector<SourceFile> user{
      {.name = "b.toml", .text = "[group]\nid = \"b\"\n"},
      {.name = "a.toml", .text = std::string(kGroup)},
  };
  const Catalog catalog = load_catalog({}, user);
  REQUIRE(catalog.groups.size() == 1);
  CHECK(catalog.groups[0].id == "mine");
  REQUIRE(catalog.errors.size() == 1);
  CHECK(catalog.errors[0].file == "b.toml");
  CHECK_THAT(catalog.errors[0].message, ContainsSubstring("title"));
}

TEST_CASE("a user group replaces a built-in group of the same id", "[rules]") {
  const std::string builtin_text =
      "[group]\nid = \"mine\"\ntitle = \"Built in\"\n[[rule]]\nid = \"x\"\ntitle = \"X\"\n"
      "name = \"x\"\nexplain = \"e\"\n";
  const std::vector<SourceFile> builtin{
      {.name = "mine.toml", .text = builtin_text},
      {.name = "mine.extra.toml",
       .text = "[[rule]]\nid = \"y\"\ntitle = \"Y\"\nname = \"y\"\nexplain = "
               "\"e\"\n"},
  };
  const Catalog both = load_catalog(builtin, {});
  REQUIRE(both.groups.size() == 1);
  CHECK(both.groups[0].rules.size() == 2);
  CHECK(both.groups[0].builtin);

  const std::vector<SourceFile> user{{.name = "my.toml", .text = std::string(kGroup)},
                                     {.name = "zz.toml", .text = std::string(kGroup)}};
  const Catalog replaced = load_catalog(builtin, user);
  REQUIRE(replaced.groups.size() == 1);
  CHECK_FALSE(replaced.groups[0].builtin);
  CHECK(replaced.groups[0].replaces_builtin);
  CHECK(replaced.groups[0].title == "Mine");
  REQUIRE(replaced.errors.size() == 1);
  CHECK(replaced.errors[0].file == "zz.toml");
}

TEST_CASE("disabled rules round-trip through the settings file", "[rules]") {
  const auto settings = parse_settings("off = [\"macos/ds-store\"]\n", "settings.toml");
  REQUIRE(settings);
  CHECK(settings->off == std::vector<std::string>{"macos/ds-store"});
  Settings changed = *settings;
  CHECK(set_off(changed, "a/b", true));
  CHECK_FALSE(set_off(changed, "a/b", true));
  CHECK(set_off(changed, "macos/ds-store", false));
  const auto again = parse_settings(settings_text(changed), "settings.toml");
  REQUIRE(again);
  CHECK(again->off == std::vector<std::string>{"a/b"});
}

TEST_CASE("a rules settings rewrite preserves the last scan opt-out", "[rules]") {
  const auto settings = parse_settings("[cache]\nlast_scan = false\n", "s.toml");
  REQUIRE(settings);
  CHECK_FALSE(settings->last_scan);
  const auto again = parse_settings(settings_text(*settings), "s.toml");
  REQUIRE(again);
  CHECK_FALSE(again->last_scan);
  CHECK_FALSE(parse_settings("cache.last_scan = 1", "s.toml"));
  CHECK_FALSE(parse_settings("cache.last_scn = true", "s.toml"));
}

TEST_CASE("bad settings are refused with the key", "[rules]") {
  const auto bad = parse_settings("[cache]\nlast_scn = true\n", "settings.toml");
  REQUIRE_FALSE(bad);
  CHECK(bad.error().key == "last_scn");
  CHECK(bad.error().line == 2);
  CHECK_FALSE(parse_settings("off = 1\n", "s.toml"));
  CHECK_FALSE(parse_settings("colour = 1\n", "s.toml"));
  CHECK(parse_settings("off = []\n", "s.toml"));
}

std::string deep_key(std::size_t parts) {
  std::string key = "x";
  for (std::size_t i = 1; i < parts; ++i) key += ".y";
  return key;
}

TEST_CASE("a hostile file is refused before the parser sees it", "[rules]") {
  // 100,000 dotted parts made the parser recurse until the stack ended.
  const std::string deep = "[group]\nid = \"g\"\ntitle = \"G\"\n" + deep_key(100000) + " = 1\n";
  const auto group = parse_group(deep, "deep.toml");
  REQUIRE_FALSE(group);
  CHECK(group.error().file == "deep.toml");
  CHECK(group.error().line == 4);
  CHECK_THAT(group.error().message, ContainsSubstring("16"));
  const auto settings = parse_settings("[" + deep_key(100000) + "]\n", "settings.toml");
  REQUIRE_FALSE(settings);
  CHECK(settings.error().line == 1);
  CHECK_FALSE(parse_settings("a = { " + deep_key(17) + " = 1 }\n", "s.toml"));
  CHECK_FALSE(parse_settings("\"a\" . 'b'.c.d.e.f.g.h.i.j.k.l.m.n.o.p.q = 1\n", "s.toml"));
  // 16 parts, dots in strings and in numbers are fine.
  const auto fine =
      parse_settings(deep_key(16) + " = \"a.b.c.d.e.f.g.h.i.j.k.l.m.n.o.p.q.r\"\n", "s.toml");
  REQUIRE_FALSE(fine);
  CHECK_THAT(fine.error().message, ContainsSubstring("unknown key"));

  const std::string long_line = "off = [\"" + std::string(5000, 'a') + "\"]\n";
  const auto wide = parse_settings("\n" + long_line, "settings.toml");
  REQUIRE_FALSE(wide);
  CHECK(wide.error().line == 2);
  CHECK_THAT(wide.error().message, ContainsSubstring("4 KB"));

  std::string many = "[group]\nid = \"g\"\ntitle = \"G\"\n";
  for (int i = 0; i < 2001; ++i) many += "[[rule]]\n";
  const auto crowded = parse_group(many, "many.toml");
  REQUIRE_FALSE(crowded);
  CHECK_THAT(crowded.error().message, ContainsSubstring("rules"));
}

}  // namespace
}  // namespace maior::rules
