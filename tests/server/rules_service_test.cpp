#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "api/api.h"
#include "query/node.h"
#include "removal/dialog.h"
#include "removal/question_json.h"
#include "rules/builtin.h"
#include "server/agent_review.h"
#include "server/last_scan.h"
#include "server/service.h"
#include "server/state_file.h"
#include "server/system.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kUserRules = R"([group]
id = "mine"
title = "Mine"

[[rule]]
id = "cache"
title = "Cache"
kind = "folder"
name = "cache"
explain = "A cache."

[[rule]]
id = "data"
title = "Data"
path = "~/root/data"
explain = "Own data."
)";

// home/root/p/node_modules, p/package.json, a/cache, b/cache, data/d; the rule and settings
// files sit in the temp home, never in the real one.
struct Env {
  explicit Env(bool deletion = true) : deletion_on(deletion) {
    test::write_file(root / "p/package.json", 100);
    test::write_file(root / "p/node_modules/m/index.js", 2000);
    test::write_file(root / "a/cache/c1", 300);
    test::write_file(root / "b/cache/c2", 200);
    test::write_file(root / "data/d", 50);
    write_rules("mine.toml", kUserRules);
  }

  void write_rules(const std::string& name, std::string_view text) const {
    fs::create_directories(config / "rules");
    test::write_text(config / "rules" / name, text);
    // A group-writable rule file is refused, and the umask may give one (Linux: 002).
    fs::permissions(config / "rules" / name, fs::perms::owner_read | fs::perms::owner_write |
                                                 fs::perms::group_read | fs::perms::others_read);
  }

  Service& start(bool review = false) {
    std::optional<DeleteOptions> deletion;
    if (deletion_on) {
      deletion = DeleteOptions{.confirmation = confirmation, .home = home.generic_string()};
    }
    service.emplace(
        root.generic_string(), disk_scanner(1), [](const std::string&) { return true; }, nullptr,
        std::move(deletion), EstimateSources{},
        RuleSources{.builtin = rules::builtin_sources(),
                    .paths = RulePaths{.rules_dir = config / "rules",
                                       .settings_file = config / "settings.toml",
                                       .home = home.generic_string()},
                    .log = log},
        std::nullopt, review);
    rescan();
    return *service;
  }

  void rescan() {
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
    service->wait_rules_idle();
  }

  [[nodiscard]] tree::NodeRef node(const std::string& relative) const {
    const auto found = query::resolve(*service->ready()->tree, (root / relative).generic_string());
    REQUIRE(found);
    return *found;
  }

  [[nodiscard]] std::string rule_at(const std::string& relative) const {
    const auto state = service->rules_state();
    REQUIRE(state->index);
    REQUIRE(state->index_scan == service->ready()->id);
    const rules::Match* match = state->index->find(node(relative));
    return match == nullptr ? std::string() : state->index->rules().rule(match->rule).id;
  }

  [[nodiscard]] std::uint64_t scan_id() const { return service->ready()->id; }

  bool deletion_on;
  test::TempDir temp;
  fs::path home = fs::canonical(temp.path());
  fs::path root = home / "root";
  fs::path config = home / ".config/maior";
  std::shared_ptr<test::FakeConfirmation> confirmation =
      std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  std::function<void(const std::string&)> log;
  std::optional<Service> service;
};

TEST_CASE("after a scan the rules match in the background", "[threads]") {
  Env env;
  Service& service = env.start();
  CHECK(env.rule_at("p/node_modules") == "developer-tools/node-modules");
  CHECK(env.rule_at("a/cache") == "mine/cache");
  CHECK(env.rule_at("data") == "mine/data");
  const auto status = service.status();
  REQUIRE(status.rules);
  CHECK(status.rules->phase == api::RulesPhase::ready);
  CHECK(status.rules->errors == 0);
}

TEST_CASE("a broken user file is reported and the rest works", "[threads]") {
  Env env;
  env.write_rules("broken.toml",
                  "[group]\nid = \"b\"\ntitle = \"B\"\n[[rule]]\nid = \"x\"\n"
                  "title = \"X\"\nkind = \"big\"\nname = \"x\"\nexplain = \"e\"\n");
  Service& service = env.start();
  CHECK(env.rule_at("a/cache") == "mine/cache");
  const auto state = service.rules_state();
  REQUIRE(state->errors.size() == 1);
  CHECK(state->errors[0].file == "broken.toml");
  CHECK(state->errors[0].line == 7);
  CHECK(service.status().rules->errors == 1);
}

TEST_CASE("a user rule file that others may change is not read", "[threads][posix]") {
  Env env;
  test::set_file_mode(env.config / "rules/mine.toml", 0666);
  Service& service = env.start();
  CHECK(env.rule_at("a/cache").empty());
  const auto state = service.rules_state();
  REQUIRE(state->errors.size() == 1);
  CHECK_THAT(state->errors[0].message, ContainsSubstring("others may not change"));
}

TEST_CASE("disabling a rule preserves other settings and existing marks", "[threads]") {
  Env env;
  const fs::path file = env.config / "settings.toml";
  test::write_text(file, "[cache]\nlast_scan = false\n");
  fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
  Service& service = env.start();
  REQUIRE(service.add_to_set(env.scan_id(), env.node("a/cache"), service.status().set->revision));
  REQUIRE(
      service.keep_in_set(env.scan_id(), env.node("a/cache/c1"), service.status().set->revision));
  const auto before = service.status().set->revision;
  REQUIRE(service.set_rule_off("mine/cache", true));
  service.wait_rules_idle();
  CHECK(env.rule_at("a/cache").empty());
  CHECK(env.rule_at("data") == "mine/data");
  CHECK(env.rule_at("p/node_modules") == "developer-tools/node-modules");
  if (test::kFileModes) CHECK(test::file_mode(file) == 0600);
  const auto text = test::read_text(file);
  CHECK_THAT(text, ContainsSubstring("\"mine/cache\""));
  CHECK_THAT(text, ContainsSubstring("last_scan = false"));
  CHECK_FALSE(service.set_rule_off("mine/none", true));
  REQUIRE(service.set_rule_off("mine/cache", false));
  service.wait_rules_idle();
  CHECK(env.rule_at("a/cache") == "mine/cache");
  env.rescan();
  const auto current = service.delete_set(false).value();
  CHECK(current.revision == before);
  CHECK(current.kept == 1);
  REQUIRE(service.undo_set(before));
  CHECK(service.delete_set(false)->kept == 0);
  CHECK(env.confirmation->asked_sets().empty());
}

TEST_CASE("two open services preserve each other's switches and a manual cache opt-out",
          "[threads]") {
  Env env(false);
  const test::TempHome home(env.home);
  const auto file = env.config / "settings.toml";
  Service& second = env.start();
  Service first(env.root.generic_string(), disk_scanner(1), nullptr, nullptr, {}, {},
                RuleSources{.paths = default_rule_paths()});
  REQUIRE(first.set_rule_off("mine/cache", true));
  REQUIRE(write_state_file(file, test::read_text(file) + "\n[cache]\nlast_scan = false\n"));
  REQUIRE(second.set_rule_off("mine/data", true));
  second.wait_rules_idle();
  CHECK(env.rule_at("a/cache").empty());
  CHECK(env.rule_at("data").empty());
  CHECK_FALSE(second.rules_state()->settings.last_scan);

  // An unchanged switch still refreshes the window, without rewriting the file.
  const auto text = test::read_text(file) + "# owner comment\n";
  REQUIRE(write_state_file(file, text));
  REQUIRE(first.set_rule_off("mine/cache", true));
  CHECK(first.rules_state()->settings.off == second.rules_state()->settings.off);
  CHECK_FALSE(first.rules_state()->settings.last_scan);
  CHECK(test::read_text(file) == text);

  env.service.reset();
  env.start();
  CHECK(env.rule_at("a/cache").empty());
  CHECK(env.rule_at("data").empty());
  const auto options = last_scan_options(env.root.generic_string(), {}, false, false);
  REQUIRE(options);
  CHECK_FALSE(options->enabled);
}

TEST_CASE("a rule change reads after locking and has a bounded wait", "[threads]") {
  using namespace std::chrono_literals;
  Env env(false);
  Service& service = env.start();
  const auto before = service.rules_state();
  const auto file = env.config / "settings.toml";
  auto writer = lock_state_file(file).value();
  auto edit =
      std::async(std::launch::async, [&] { return service.set_rule_off("mine/data", true); });
  SECTION("another writer finishes") {
    const auto waiting = edit.wait_for(50ms);
    const auto saved = write_state_file(file, "off = [\"mine/cache\"]\n");
    writer = Fd{};
    REQUIRE(saved);
    REQUIRE(edit.get());
    CHECK(waiting == std::future_status::timeout);
    CHECK(service.rules_state()->settings.off ==
          std::vector<std::string>{"mine/cache", "mine/data"});
  }
  SECTION("another writer stalls") {
    const auto status = edit.wait_for(3s);
    writer = Fd{};
    const auto result = edit.get();
    CHECK(status == std::future_status::ready);
    REQUIRE_FALSE(result);
    CHECK(result.error().error == api::RulesError::write_failed);
    CHECK_THAT(result.error().message, ContainsSubstring("timed out"));
    CHECK_FALSE(fs::exists(file));
    CHECK(service.rules_state() == before);
    CHECK(service.set_rule_off("mine/data", true));
  }
}

TEST_CASE("settings survive a restart and an invalid file needs repair", "[threads]") {
  Env env;
  env.start();
  REQUIRE(env.service->set_rule_off("mine/cache", true));
  env.service.reset();
  Service& again = env.start();
  CHECK(env.rule_at("a/cache").empty());

  test::write_text(env.config / "settings.toml", "off = 3\n");
  again.reload_rules();
  again.wait_rules_idle();
  const auto state = again.rules_state();
  REQUIRE(state->settings_error);
  CHECK(state->settings_error->key == "off");
  CHECK(env.rule_at("a/cache") == "mine/cache");
  CHECK(test::read_text(env.config / "settings.toml") == "off = 3\n");
  const auto refused = again.set_rule_off("mine/data", true);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().error == api::RulesError::write_failed);
  CHECK_THAT(refused.error().message, ContainsSubstring("settings.toml"));
  CHECK_THAT(refused.error().message, ContainsSubstring("off"));
  CHECK(again.rules_state() == state);
  CHECK(test::read_text(env.config / "settings.toml") == "off = 3\n");
  REQUIRE(write_state_file(env.config / "settings.toml", "[cache]\nlast_scan = false\n"));
  REQUIRE(again.set_rule_off("mine/data", true));
  CHECK_FALSE(again.rules_state()->settings_error);
  CHECK_FALSE(again.rules_state()->settings.last_scan);
  CHECK_THAT(test::read_text(env.config / "settings.toml"), ContainsSubstring("mine/data"));
}

TEST_CASE("a switch cannot replace unreadable settings or create an unreadable list", "[threads]") {
  Env env(false);
  Service& service = env.start();
  const auto before = service.rules_state();
  const auto file = env.config / "settings.toml";
  std::string text;
  SECTION("a parse error since startup") { text = "off = 3\n"; }
  SECTION("the file is too large to read") { text.assign(1024 * 1024 + 1, ' '); }
  SECTION("the off list is full") {
    text = "off = [";
    for (int i = 0; i < 100; ++i) text += std::format("\"other/{}\",", i);
    text += "]\n";
  }
  REQUIRE(write_state_file(file, text));
  const auto result = service.set_rule_off("mine/data", true);
  REQUIRE_FALSE(result);
  CHECK(result.error().error == api::RulesError::write_failed);
  CHECK(service.rules_state() == before);
  CHECK(test::read_text(file) == text);
}

TEST_CASE("rule edits preserve unsafe settings and refuse linked locks", "[threads][posix]") {
  Env env(false);
  Service& service = env.start();
  const auto file = env.config / "settings.toml";
  const auto other = env.config / "other";
  const std::string text = "[cache]\nlast_scan = false\n";
  REQUIRE(write_state_file(other, text));
  SECTION("another user may change the file") {
    REQUIRE(write_state_file(file, text));
    test::set_file_mode(file, 0666);
    CHECK_FALSE(service.set_rule_off("mine/cache", true));
    CHECK(test::file_mode(file) == 0666);
    CHECK(test::read_text(file) == text);
  }
  SECTION("the settings are a link") {
    fs::create_symlink(other, file);
    CHECK_FALSE(service.set_rule_off("mine/cache", true));
    CHECK(fs::is_symlink(file));
  }
  SECTION("the lock is a link") {
    fs::create_symlink(other, env.config / "settings.toml.lock");
    CHECK_FALSE(service.set_rule_off("mine/cache", true));
    CHECK_FALSE(fs::exists(file));
  }
  CHECK(test::read_text(other) == text);
}

TEST_CASE("reload and rescan read new rule files", "[threads]") {
  Env env;
  Service& service = env.start();
  CHECK(env.rule_at("data/d").empty());
  env.write_rules("more.toml",
                  "[group]\nid = \"more\"\ntitle = \"More\"\n[[rule]]\nid = \"d\"\n"
                  "title = \"D\"\nname = \"d\"\nexplain = \"e\"\n");
  service.reload_rules();
  service.wait_rules_idle();
  CHECK(env.rule_at("data/d") == "more/d");
  fs::remove(env.config / "rules/more.toml");
  env.rescan();
  CHECK(env.rule_at("data/d").empty());
}

TEST_CASE("rule matches cannot change the local or remote set confirmation", "[threads]") {
  Env env;
  env.confirmation = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Service& service = env.start();
  for (const auto* path : {"a/cache", "data", "p/node_modules"}) {
    REQUIRE(service.add_to_set(env.scan_id(), env.node(path), service.status().set->revision));
  }
  const auto revision = service.status().set->revision;
  const auto ask = [&] {
    REQUIRE(service.start_set_delete(env.scan_id(), revision));
    service.wait_until_idle();
    REQUIRE(service.set_delete_progress().state == api::DeleteState::cancelled);
    CHECK(service.status().set->revision == revision);
  };
  REQUIRE(env.rule_at("a/cache") == "mine/cache");
  REQUIRE(env.rule_at("data") == "mine/data");
  ask();
  REQUIRE(service.set_rule_off("mine/cache", true));
  service.wait_rules_idle();
  REQUIRE(env.rule_at("a/cache").empty());
  REQUIRE(env.rule_at("data") == "mine/data");
  ask();
  REQUIRE(service.set_rule_off("mine/data", true));
  service.wait_rules_idle();
  REQUIRE(env.rule_at("data").empty());
  ask();

  const auto asked = env.confirmation->asked_sets();
  REQUIRE(asked.size() == 3);
  REQUIRE(asked.front().places == 3);
  const auto original = removal::dialog_text(asked.front());
  const auto wire = removal::question_json(asked.front());
  for (const auto& question : asked) {
    const auto text = removal::dialog_text(question);
    CHECK(text.title == original.title);
    CHECK(text.message == original.message);
    CHECK_FALSE(text.message.contains("rule files"));
    CHECK(removal::question_json(question) == wire);
  }
  CHECK(fs::exists(env.root / "a/cache/c1"));
  CHECK(fs::exists(env.root / "data/d"));
  CHECK(fs::exists(env.root / "p/node_modules/m/index.js"));
}

TEST_CASE("an exception in the rule thread ends nothing", "[threads]") {
  Env env;
  env.log = [](const std::string&) { throw std::runtime_error("no log"); };
  Service& service = env.start();
  CHECK(service.rules_state()->phase == api::RulesPhase::ready);
  env.rescan();
  CHECK(service.status().state == api::ScanState::ready);
}

TEST_CASE("rule settings work without delete permission", "[threads]") {
  Env env(false);
  Service& service = env.start();
  REQUIRE(service.set_rule_off("mine/cache", true));
  service.wait_rules_idle();
  CHECK(env.rule_at("a/cache").empty());
  CHECK_FALSE(service.status().set);
}

TEST_CASE("rules never change a review in any session mode", "[threads]") {
  for (const std::string mode : {"read", "review", "delete"}) {
    INFO(mode);
    Env env(mode == "delete");
    const test::TempHome home(env.home);
    auto& service = env.start(mode != "read");
    const api::Api api(service, {.token = "owner-only", .port = 4321}, {});
    const auto request = [&](std::string method, std::string path) {
      return api.handle({.method = std::move(method),
                         .path = "/api/v1/rules/" + path,
                         .host = "127.0.0.1:4321",
                         .token = "owner-only"});
    };
    CHECK(service.status().review_enabled == (mode != "read"));
    CHECK(service.status().delete_enabled == (mode == "delete"));
    const auto listing = request("GET", "places");
    REQUIRE(listing.status == 200);
    if (mode != "read") {
      REQUIRE(
          service.add_to_set(env.scan_id(), env.node("a/cache"), service.status().set->revision));
      REQUIRE(service.keep_in_set(env.scan_id(), env.node("a/cache/c1"),
                                  service.status().set->revision));
      CHECK(request("GET", "places").body == listing.body);
      const auto denied = test::json_of(agent_review(service, R"({"op":"rules/all-safe"})"));
      CHECK(*denied.find("error")->string() == "bad_request");
    }
    const auto before = service.status().set;
    for (const std::string action : {"all-safe", "level", "no-suggest", "suggest"}) {
      CHECK(request("POST", action).status == 404);
    }
    REQUIRE(request("GET", "groups").status == 200);
    REQUIRE(request("POST", "reload").status == 200);
    service.wait_rules_idle();
    if (before) {
      const auto after = service.delete_set(false).value();
      CHECK(after.revision == before->revision);
      CHECK(after.kept == 1);
      CHECK(after.members.size() == 1);
    } else {
      CHECK_FALSE(service.status().set);
    }
    CHECK(env.confirmation->asked_sets().empty());
    CHECK(env.confirmation->asked().empty());
    CHECK(fs::exists(env.root / "a/cache/c1"));
  }
}

TEST_CASE("a delete updates the tree and the rules match it", "[threads]") {
  Env env;
  Service& service = env.start();
  REQUIRE(service.start_delete(env.scan_id(), env.node("a/cache")));
  service.wait_until_idle();
  service.wait_rules_idle();
  const auto state = service.rules_state();
  CHECK(state->index_scan == env.scan_id());
  CHECK(env.rule_at("b/cache") == "mine/cache");
  CHECK_FALSE(query::resolve(*service.ready()->tree, (env.root / "a/cache").generic_string()));
}

}  // namespace
}  // namespace maior::server
