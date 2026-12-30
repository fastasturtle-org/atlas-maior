#include <catch2/catch_test_macros.hpp>

#include "rules/matcher.h"
#include "rules/rule_trees.h"

namespace maior::rules {
namespace {

using test::rule_of;
using test::rule_tree;

TEST_CASE("rules of the Claude Code folders", "[rules]") {
  const tree::Tree home = rule_tree(
      "/Users/me",
      {".claude/settings.json", ".claude/projects/-Users-me-dev/s.jsonl", ".claude/file-history/x",
       ".claude/cache/x", ".claude/paste-cache/x", ".claude/shell-snapshots/x", ".claude/debug/x",
       "Library/Application Support/Claude/x", "Library/Application Support/Claude-3p/x",
       "Library/Caches/claude-cli-nodejs/x", "Library/Caches/com.anthropic.claudefordesktop/x",
       "Library/Caches/com.anthropic.claudefordesktop.ShipIt/x"});
  const auto index = match(home, test::builtin_rules("/Users/me"));
  CHECK(rule_of(*index, home, ".claude") == "claude/code-home");
  CHECK(rule_of(*index, home, ".claude/projects") == "claude/transcripts");
  CHECK(rule_of(*index, home, ".claude/file-history") == "claude/file-history");
  for (const char* cache :
       {".claude/cache", ".claude/paste-cache", ".claude/shell-snapshots", ".claude/debug"}) {
    CHECK(rule_of(*index, home, cache) == "claude/code-caches");
  }
  CHECK(rule_of(*index, home, "Library/Application Support/Claude") == "claude/app-data");
  CHECK(rule_of(*index, home, "Library/Application Support/Claude-3p") == "claude/app-data");
  CHECK(rule_of(*index, home, "Library/Caches/claude-cli-nodejs") == "claude/cli-cache");
  CHECK(rule_of(*index, home, "Library/Caches/com.anthropic.claudefordesktop") ==
        "claude/app-cache");
  CHECK(rule_of(*index, home, "Library/Caches/com.anthropic.claudefordesktop.ShipIt") ==
        "claude/app-cache");

  const tree::Tree tmp = rule_tree(
      "/private/tmp", {"claude-502/s/123/scratchpad/x", "claude-mcp-bridge/y", "other/z"});
  const auto temp = match(tmp, test::builtin_rules("/Users/me"));
  CHECK(rule_of(*temp, tmp, "claude-502") == "claude/temp");
  const auto set = test::builtin_rules("/Users/me");
  const CompiledRule& claude_temp = set->rule(*set->find("claude/temp"));
  CHECK(claude_temp.source->explain ==
        "Temporary working directories for current and past Claude Code sessions.");
  CHECK(rule_of(*temp, tmp, "claude-mcp-bridge") == "claude/temp");
  CHECK(rule_of(*temp, tmp, "other").empty());
}

}  // namespace
}  // namespace maior::rules
