#include "server/agent_review.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "api/api.h"
#include "query/node.h"
#include "server/set_file.h"
#include "server/state_file.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/mark_commit.h"
#include "support/temp_dir.h"
#include "util/json.h"
#include "util/path_root.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
constexpr std::string_view kList = R"({"op":"set.list"})";

struct Env {
  Env() {
    test::write_text(root / "build/file", "test");
    test::write_text(root / "out/file", "out");
    test::write_text(root / "cache/a/keep", "owner");
    test::write_text(root / "cache/a/take", "cache");
  }

  Service& start(bool grant = true, bool deletion = false) {
    std::optional<DeleteOptions> options;
    if (deletion) {
      options = DeleteOptions{.confirmation = confirm,
                              .home = home.generic_string(),
                              .set_file = default_delete_set_file()};
    }
    service.emplace(root.generic_string(), scans.scanner(), nullptr, nullptr, options,
                    EstimateSources{}, std::nullopt, std::nullopt, grant);
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
    REQUIRE(service->ready());
    return *service;
  }

  std::string path(std::string_view suffix) const {
    return root.generic_string() + "/" + std::string(suffix);
  }

  tree::NodeRef node(std::string_view name) const {
    return query::resolve(*service->ready()->tree, path(name)).value();
  }

  std::uint64_t scan() const { return service->ready()->id; }
  std::uint64_t revision() const { return service->delete_set(false).value().revision; }

  JsonValue send(std::string_view request) {
    return test::json_of(agent_review(*service, request));
  }

  std::string proposal(const std::vector<std::string>& paths,
                       std::optional<std::uint64_t> expected = std::nullopt,
                       std::optional<std::uint64_t> id = std::nullopt) {
    JsonWriter writer;
    writer.begin_object();
    writer.key("op");
    writer.string("set.add");
    writer.key("scan_id");
    writer.integer(id.value_or(scan()));
    writer.key("revision");
    writer.integer(expected.value_or(revision()));
    writer.key("paths");
    writer.begin_array();
    for (const auto& name : paths) writer.string(name);
    writer.end_array();
    writer.end_object();
    return writer.text();
  }

  JsonValue propose(const std::vector<std::string>& paths,
                    std::optional<std::uint64_t> expected = std::nullopt,
                    std::optional<std::uint64_t> id = std::nullopt) {
    return send(proposal(paths, expected, id));
  }

  test::TempDir temp;
  fs::path home = fs::canonical(temp.path());
  fs::path root = home / "tree";
  test::TempHome guard{home};
  test::HeldScans scans;
  std::shared_ptr<test::FakeConfirmation> confirm =
      std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  std::optional<Service> service;
};

std::string code(const JsonValue& body) {
  JsonFields fields(&body);
  const auto error = fields.text("error");
  CHECK_FALSE(fields.text("message").empty());
  REQUIRE(fields.ok());
  return error;
}

std::vector<std::string> results(const JsonValue& body) {
  REQUIRE(body.find("results"));
  REQUIRE(body.find("results")->array());
  std::vector<std::string> labels;
  for (const auto& item : *body.find("results")->array()) {
    JsonFields fields(&item);
    labels.push_back(fields.text("result"));
    CHECK_FALSE(fields.text("path").empty());
    REQUIRE(fields.ok());
  }
  return labels;
}

TEST_CASE("proposals refuse a substituted folder even if the original file was moved back") {
  Env env;
  env.start();
  const auto revision = env.revision();
  fs::rename(env.root / "build", env.root / "original");
  fs::create_directory(env.root / "build");
  fs::rename(env.root / "original/file", env.root / "build/file");
  CHECK(code(env.propose({env.path("out"), env.path("build")})) == "changed");
  CHECK(code(env.propose({env.path("build/file")})) == "changed");
  CHECK(env.revision() == revision);
  CHECK(env.confirm->asked().empty());
}

TEST_CASE("a delete-capable server grants no agent access by default") {
  Env env;
  env.start(false, true);
  CHECK(code(env.send(kList)) == "review_off");
  CHECK(code(env.propose({env.path("out")})) == "review_off");
  CHECK(env.service->delete_set(false)->members.empty());
  CHECK(env.confirm->asked_sets().empty());
}

TEST_CASE("even an authorized agent cannot dispatch another operation or change the server") {
  Env env;
  env.start(true, true);
  const auto revision = env.revision();
  for (const auto* request :
       {"",
        "[]",
        "{",
        R"({"op":"delete"})",
        R"({"op":"set.delete","confirm":true})",
        R"({"op":"set.mark-drive-folder","scan_id":1,"revision":0,"paths":["C:/Studio"]})",
        R"({"op":"set.add","scan_id":1,"revision":0,"paths":["C:/Studio"],"owner_reviewed":true})",
        R"({"op":"POST","path":"/api/v1/set/mark-drive-folder"})",
        R"({"op":"set.undo"})",
        R"({"op":"set.clear"})",
        R"({"op":"set.keep"})",
        R"({"op":"set.remove"})",
        R"({"op":"set.unkeep"})",
        R"({"op":"runner"})",
        R"({"op":"rescan"})",
        R"({"op":"ssh"})",
        R"({"op":"set.list","tree":"other"})",
        R"({"op":"set.list","op":"delete"})",
        R"({"op":"set.list","allow_delete":true})",
        R"({"op":"set.add","scan_id":1,"revision":0,"paths":["/x"],"confirm":true})",
        R"({"op":"set.add","scan_id":1,"paths":["/x"]})",
        R"({"op":"set.add","revision":0,"paths":["/x"]})",
        R"({"op":"set.add","scan_id":1,"revision":0,"paths":[]})",
        R"({"op":"set.add","scan_id":1,"revision":0,"paths":"/x"})",
        R"({"op":"POST","path":"/api/v1/set/delete"})"}) {
    INFO(request);
    CHECK(code(env.send(request)) == "bad_request");
  }
  CHECK(env.revision() == revision);
  CHECK(env.confirm->asked().empty());
  CHECK(env.confirm->asked_sets().empty());
  CHECK(env.service->delete_enabled());
  const auto listing = env.send(kList);
  CHECK(*listing.find("delete_enabled")->boolean());
  CHECK(listing.find("token") == nullptr);
}

TEST_CASE("the proposal parser enforces both batch size limits", "[proposal-limits]") {
  Env env;
  env.start();
  // An old scan distinguishes a well-formed request from a parsing error without editing marks.
  const auto stale = env.scan() + 1;
  const auto revision = env.revision();
  std::vector<std::string> paths(1000, env.path("build"));
  auto request = env.proposal(paths, revision, stale);
  request.resize(1024 * 1024, ' ');
  CHECK(code(env.send(request)) == "stale_scan");
  request += ' ';
  CHECK(code(env.send(request)) == "bad_request");
  paths.push_back(env.path("out"));
  CHECK(code(env.propose(paths, revision, stale)) == "bad_request");
  CHECK(env.revision() == revision);
}

TEST_CASE("a full batch of siblings checks exact spelling and commits as one edit") {
  Env env;
  std::vector<std::string> paths;
  for (std::size_t i = 0; i < kMaxProposalPaths; ++i) {
    const auto path = std::format("wide/file-{:04}", i);
    test::write_text(env.root / path, "test");
    paths.push_back(env.path(path));
  }
  auto& service = env.start();
  const auto before = env.revision();
  // Two renames work on case-insensitive volumes as well. A stat by the
  // old spelling can still succeed with unchanged identity and metadata.
  const auto renamed = env.root / "wide/FILE-0999";
  fs::rename(paths.back(), env.home / "aside");
  fs::rename(env.home / "aside", renamed);
  const auto rejected = env.propose(paths);
  CHECK(code(rejected) == "changed");
  CHECK(JsonFields(&rejected).text("path") == paths.back());
  CHECK(env.revision() == before);
  CHECK(service.delete_set(false)->members.empty());
  fs::rename(renamed, env.home / "aside");
  fs::rename(env.home / "aside", paths.back());
  const auto added = env.propose(paths);
  CHECK(results(added) == std::vector<std::string>(paths.size(), "added"));
  CHECK(env.revision() == before + 1);
  CHECK(service.delete_set(false)->present == paths.size());
  REQUIRE(service.undo_set(before + 1));
  CHECK(service.delete_set(false)->members.empty());
}

TEST_CASE("exact names are checked independently for shared ancestors and different parents") {
  Env env;
  test::write_text(env.root / "build/more", "ok");
  env.start();
  SECTION("a sibling in another directory cannot satisfy a missing name") {
    fs::rename(env.root / "out/file", env.home / "aside");
    fs::rename(env.home / "aside", env.root / "out/FILE");
  }
  SECTION("an intermediate directory changed case") {
    fs::rename(env.root / "out", env.home / "aside");
    fs::rename(env.home / "aside", env.root / "OUT");
  }
  const auto result =
      env.propose({env.path("build/file"), env.path("build/more"), env.path("out/file")});
  CHECK(code(result) == "changed");
  CHECK(JsonFields(&result).text("path") == env.path("out/file"));
  CHECK(env.service->delete_set(false)->members.empty());
}

TEST_CASE("local review is independent of delete and grants no delete endpoint") {
  Env env;
  Service& service = env.start();
  const api::Api api(service, {.token = "owner-only", .port = 4321}, {});
  const auto call = [&](std::string method, std::string route) {
    return api.handle({.method = std::move(method),
                       .path = "/api/v1/" + route,
                       .host = "127.0.0.1:4321",
                       .token = "owner-only"});
  };
  const auto status = test::json(call("GET", "status"));
  CHECK(*status.find("review_enabled")->boolean());
  CHECK_FALSE(*status.find("delete_enabled")->boolean());
  const auto listing = env.send(kList);
  CHECK(*listing.find("review_enabled")->boolean());
  CHECK_FALSE(*listing.find("delete_enabled")->boolean());
  CHECK(*listing.find("scan_id")->number()->count == env.scan());
  CHECK(*listing.find("revision")->number()->count == env.revision());
  CHECK(call("GET", "set").status == 200);
  CHECK(call("POST", "set.add").status == 404);
  for (const auto route : {"set/delete", "delete"}) {
    for (const auto method : {"GET", "POST"}) {
      const auto response = call(method, route);
      CHECK(response.status == 403);
      CHECK(test::error_code(response) == "delete_off");
    }
  }
  REQUIRE(results(env.propose({env.path("build")})) == std::vector<std::string>{"added"});
  CHECK_FALSE(service.start_delete(env.scan(), env.node("build")));
  CHECK_FALSE(service.start_set_delete(env.scan(), env.revision()));
  CHECK(fs::exists(env.root / "build/file"));
  CHECK(service.status().set->places == 1);
  CHECK(service.status().set->revision == env.revision());
  const auto from_browser = test::json(call("GET", "set"));
  CHECK(from_browser.find("members")->array()->size() == 1);
}

TEST_CASE("one proposal is one revision and one Undo, including exclusions and duplicates") {
  Env env;
  Service& service = env.start();
  REQUIRE(service.add_to_set(env.scan(), env.node("cache/a"), env.revision()));
  REQUIRE(service.keep_in_set(env.scan(), env.node("cache/a/keep"), env.revision()));
  const auto before = env.revision();
  const auto added = env.propose({env.path("build/file"), env.path("build"), env.path("out"),
                                  env.path("out"), env.path("cache/a"), env.path("cache/a/keep")});
  CHECK(results(added) ==
        std::vector<std::string>{"inside", "added", "added", "duplicate", "present", "excluded"});
  CHECK(*added.find("revision")->number()->count == before + 1);
  CHECK(env.revision() == before + 1);
  CHECK(service.delete_set(false)->members.size() == 3);
  const auto repeated = env.propose({env.path("build"), env.path("build/file")});
  CHECK(results(repeated) == std::vector<std::string>{"present", "inside"});
  CHECK(env.revision() == before + 1);
  CHECK(service.undo_set(before).error().error == api::DeleteError::stale_revision);
  REQUIRE(service.undo_set(before + 1));
  const auto restored = service.delete_set(false).value();
  REQUIRE(restored.members.size() == 1);
  CHECK(restored.members[0].path == env.path("cache/a"));
  REQUIRE(restored.members[0].kept.size() == 1);
  CHECK(restored.members[0].kept[0].path == env.path("cache/a/keep"));
  CHECK(results(env.propose({env.path("cache")})) == std::vector<std::string>{"added"});
  const auto parent = service.delete_set(false).value();
  REQUIRE(parent.members.size() == 1);
  REQUIRE(parent.members[0].kept.size() == 1);
  CHECK(parent.members[0].kept[0].path == env.path("cache/a/keep"));
  env.start();
  CHECK(env.service->delete_set(false)->kept == 1);
}

TEST_CASE("an agent mark keeps its kind and a batch cannot resume or cover a paused item") {
  Env env;
  env.start();
  REQUIRE(results(env.propose({env.path("build/file")})) == std::vector<std::string>{"added"});
  fs::rename(env.root / "build/file", env.home / "original");
  test::write_text(env.root / "build/file/new", "other data");
  env.start();
  const auto listed = env.send(kList);
  REQUIRE(listed.find("members")->array()->size() == 1);
  const auto& member = listed.find("members")->array()->front();
  REQUIRE(member.find("paused_id"));
  CHECK(member.find("paused_id")->number()->count == env.node("build/file").value());
  CHECK(listed.find("present")->number()->count == 0);
  const auto before = env.revision();
  for (const auto* path : {"build", "build/file", "build/file/new"}) {
    CHECK(code(env.propose({env.path("out"), env.path(path)})) == "changed");
    CHECK(env.revision() == before);
  }
  CHECK(results(env.propose({env.path("out")})) == std::vector<std::string>{"added"});
  CHECK(env.service->delete_set(false)->present == 1);
  CHECK(env.confirm->asked_sets().empty());
}

TEST_CASE("invalid, missing or protected paths reject the whole batch and preserve Undo") {
  Env env;
  auto& service = env.start();
  REQUIRE(service.add_to_set(env.scan(), env.node("cache"), env.revision()));
  const auto revision = env.revision();
  const auto file = default_delete_set_file().value();
  const auto bytes = test::read_text(file);
  const auto volume = env.root.root_path().generic_string();
  for (const auto& [path, reason] : std::vector<std::pair<std::string, std::string>>{
           {"out", "bad_request"},
           {env.path("./out"), "bad_request"},
           {env.path("build/../out"), "bad_request"},
           {env.path("out/"), "bad_request"},
           {env.path("out//file"), "bad_request"},
           {env.path("out") + '\0', "bad_request"},
           {env.root.generic_string(), "protected"},
           {volume, "protected"},
           {volume + "outside-scan", "not_found"},
           {env.path("OUT"), "not_found"},
           {env.path("absent"), "not_found"},
           {env.root.generic_string() + "-other/out", "not_found"}}) {
    INFO(path);
    CHECK(code(env.propose({env.path("build"), path})) == reason);
    CHECK(env.revision() == revision);
    CHECK(test::read_text(file) == bytes);
  }
  CHECK(code(env.propose(std::vector<std::string>(1001, env.path("build")))) == "bad_request");
  REQUIRE(service.undo_set(revision));
  CHECK(service.delete_set(false)->members.empty());
}

TEST_CASE("an agent cannot rebase a stale scan or overwrite another window's edit") {
  Env env;
  auto& service = env.start();
  const auto scan = env.scan();
  const auto revision = env.revision();
  REQUIRE(service.add_to_set(scan, env.node("build"), revision));
  CHECK(code(env.propose({env.path("out")}, revision)) == "stale_revision");
  env.scans.hold();
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  const auto while_scanning = env.propose({env.path("out")});
  env.scans.let_go();
  service.wait_until_idle();
  CHECK(code(while_scanning) == "scan_running");
  CHECK(code(env.propose({env.path("out")}, env.revision(), scan)) == "stale_scan");
  CHECK(service.delete_set(false)->members.size() == 1);
}

void await_publication(Service& service, const auto& writer, Fd& blocked) {
  using namespace std::chrono_literals;
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (!MarkCommitTest::publishing(service)) {
    if (std::chrono::steady_clock::now() >= deadline ||
        writer.wait_for(0s) == std::future_status::ready) {
      blocked = Fd{};
      FAIL("the edit did not reach publication");
    }
    std::this_thread::yield();
  }
}

TEST_CASE("status stays responsive during a slow review write and a rescan waits",
          "[publication]") {
  using namespace std::chrono_literals;
  const auto [operation, places, kept] =
      GENERATE(Catch::Generators::table<std::string, unsigned, unsigned>({
          {"add", 2, 0},
          {"keep", 1, 1},
          {"remove", 0, 0},
          {"unkeep", 1, 0},
          {"clear", 0, 0},
          {"undo", 0, 0},
          {"agent", 3, 0},
      }));
  CAPTURE(operation);
  Env env;
  auto& service = env.start(true, true);
  REQUIRE(service.add_to_set(env.scan(), env.node("cache"), env.revision()));
  if (operation == "unkeep")
    REQUIRE(service.keep_in_set(env.scan(), env.node("cache/a/keep"), env.revision()));
  const auto before = service.delete_set(false).value();
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  api::Request request{.method = "POST",
                       .path = "/api/v1/set/" + operation,
                       .params = {{"revision", std::to_string(before.revision)}},
                       .host = "localhost:4321",
                       .token = "test"};
  if (operation == "add" || operation == "keep") {
    const auto node = env.node(operation == "add" ? "build" : "cache/a/keep");
    request.params.emplace_back("id", std::to_string(node.value()));
    request.params.emplace_back("scan", std::to_string(before.scan_id));
  } else if (operation == "remove" || operation == "unkeep") {
    const auto& member = before.members.front();
    const auto entry = operation == "remove" ? member.entry : member.kept.front().entry;
    request.params.emplace_back("entry", std::to_string(entry));
  }
  const auto batch = env.proposal({env.path("build"), env.path("out")});
  const auto file = default_delete_set_file().value();
  const auto bytes = test::read_text(file);
  // Hold the real interprocess lock in this fixture until the concurrent reads finish.
  auto blocked = lock_state_file(file).value();
  auto writer = std::async(std::launch::async, [&] {
    return operation == "agent" ? agent_review(service, batch) : api.handle(request).body;
  });
  await_publication(service, writer, blocked);
  std::promise<void> entered;
  auto starting = entered.get_future();
  auto rescan = std::async(std::launch::async, [&] {
    entered.set_value();
    return service.start_rescan();
  });
  starting.wait();
  // An old review must not start a removal when the writer releases the lock.
  auto removal = std::async(std::launch::async, [&] {
    return service.start_set_delete(before.scan_id, before.revision, 17);
  });
  auto reader = std::async(std::launch::async, [&] {
    for (int i = 0; i < 100; ++i) {
      const auto status = service.status();
      if (!status.ready || status.ready->id != before.scan_id || status.scanning || !status.set ||
          status.set->revision != before.revision || status.set->places != before.members.size())
        return false;
    }
    return true;
  });
  const auto reads = reader.wait_for(2s);
  const auto pending = rescan.wait_for(50ms);
  const auto unchanged = test::read_text(file) == bytes;
  blocked = Fd{};
  const auto result = writer.get();
  const auto started = rescan.get();
  const auto refused = removal.get();
  service.wait_until_idle();
  CHECK(reads == std::future_status::ready);
  CHECK(reader.get());
  CHECK(pending == std::future_status::timeout);
  CHECK(unchanged);
  REQUIRE(started == api::RescanStart::started);
  REQUIRE_FALSE(refused);
  const auto why = refused.error().error;
  CHECK((why == api::DeleteError::stale_revision || why == api::DeleteError::scan_running ||
         why == api::DeleteError::stale_scan));
  const auto reply = test::json_of(result);
  REQUIRE(reply.find("revision"));
  CHECK(reply.find("revision")->number()->count == before.revision + 1);
  const auto after = service.delete_set(false).value();
  CHECK(after.scan_id != before.scan_id);
  CHECK(after.revision == before.revision + 1);
  CHECK(after.present == places);
  CHECK(after.kept == kept);
  CHECK(env.confirm->asked().empty());
  CHECK(env.confirm->asked_sets().empty());
}

TEST_CASE("a stuck review writer cannot hold a rescan or consume Undo",
          "[publication][mark-lock]") {
  using namespace std::chrono_literals;
  Env env;
  const auto file = default_delete_set_file().value();
  REQUIRE(save_delete_set(file, env.root.generic_string(),
                          {{.path = env.path("cache"), .kind = removal::MarkKind::folder}}));
  auto& service = env.start();
  REQUIRE(service.keep_in_set(env.scan(), env.node("cache/a/keep"), env.revision()));
  const auto before = service.delete_set(false).value();
  const auto bytes = test::read_text(file);
  const auto kept = before.members.at(0).kept.at(0).entry;
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  const api::Request request{
      .method = "POST",
      .path = "/api/v1/set/unkeep",
      .params = {{"revision", std::to_string(before.revision)}, {"entry", std::to_string(kept)}},
      .host = "localhost:4321",
      .token = "test"};
  auto blocked = lock_state_file(file).value();
  auto writer = std::async(std::launch::async, [&] { return api.handle(request); });
  await_publication(service, writer, blocked);
  auto rescan = std::async(std::launch::async, [&] { return service.start_rescan(); });
  const auto limit = std::chrono::steady_clock::now() + 3s;
  const auto wrote = writer.wait_until(limit);
  const auto scanned = rescan.wait_until(limit);
  // Release even on regression, before joining either future.
  blocked = Fd{};
  const auto result = writer.get();
  const auto started = rescan.get();
  service.wait_until_idle();
  CHECK(wrote == std::future_status::ready);
  CHECK(scanned == std::future_status::ready);
  REQUIRE(result.status == 503);
  CHECK(test::error_code(result) == "set_unavailable");
  CHECK(started == api::RescanStart::started);
  CHECK(env.scan() != before.scan_id);
  CHECK(test::read_text(file) == bytes);
  const auto after = service.delete_set(false).value();
  CHECK(after.revision == before.revision);
  CHECK(after.kept == 1);
  REQUIRE(service.undo_set(before.revision));
  CHECK(service.delete_set(false)->kept == 0);
}

TEST_CASE("a failed review write leaves the previous Undo and releases the scan", "[publication]") {
  Env env;
  auto& service = env.start();
  REQUIRE(service.add_to_set(env.scan(), env.node("cache"), env.revision()));
  const auto before = env.revision();
  const auto file = default_delete_set_file().value();
  const auto bytes = test::read_text(file);
  auto writer = file;
  writer += ".lock";
  fs::rename(writer, env.home / "original-lock");
  fs::create_directory(writer);
  const auto failed = service.keep_in_set(env.scan(), env.node("cache/a/keep"), before);
  REQUIRE_FALSE(failed);
  CHECK(failed.error().error == api::DeleteError::set_unavailable);
  CHECK(test::read_text(file) == bytes);
  CHECK(env.revision() == before);
  CHECK(service.delete_set(false)->kept == 0);
  fs::rename(writer, env.home / "bad-lock");
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  REQUIRE(service.undo_set(before));
  CHECK(service.delete_set(false)->members.empty());
}

TEST_CASE("a draft exclusion cannot cross a rescan or a replaced tree", "[publication]") {
  const bool finish = GENERATE(false, true);
  Env env;
  auto& service = env.start();
  REQUIRE(service.add_to_set(env.scan(), env.node("cache"), env.revision()));
  const auto before = env.revision();
  const auto bytes = test::read_text(default_delete_set_file().value());
  {
    const auto node = env.node("cache/a/keep");
    auto draft = MarkCommitTest::begin(service, before, env.scan(), node);
    REQUIRE(draft);
    REQUIRE(draft->set().keep(draft->scan()->tree->path(node)));
    if (!finish) env.scans.hold();
    const auto started = service.start_rescan();
    if (finish) service.wait_until_idle();
    const auto committed = MarkCommitTest::commit(service, *draft);
    env.scans.let_go();
    service.wait_until_idle();
    REQUIRE(started == api::RescanStart::started);
    REQUIRE_FALSE(committed);
    CHECK(committed.error().error ==
          (finish ? api::DeleteError::stale_scan : api::DeleteError::scan_running));
  }
  CHECK(env.revision() == before);
  CHECK(service.delete_set(false)->kept == 0);
  CHECK(test::read_text(default_delete_set_file().value()) == bytes);
  REQUIRE(service.undo_set(before));
  CHECK(service.delete_set(false)->members.empty());
}

TEST_CASE("a hard link from the scan stays protected if its other name goes") {
  Env env;
  fs::create_hard_link(env.root / "out/file", env.root / "z");
  env.start();
  fs::remove(env.root / "z");
  CHECK(code(env.propose({env.path("out/file")})) == "protected");
  CHECK(env.service->delete_set(false)->members.empty());
}

TEST_CASE("replacements and hard links cannot redirect a local proposal") {
  Env env;
  const auto outside = env.home / "outside";
  test::write_text(outside / "file", "outside");
  env.start();
  const auto revision = env.revision();
  SECTION("changed file") {
    test::write_text(env.root / "out/file", "changed");
    CHECK(code(env.propose({env.path("build"), env.path("out/file")})) == "changed");
  }
  SECTION("hard link to another name") {
    fs::create_hard_link(env.root / "out/file", outside / "alias");
    CHECK(code(env.propose({env.path("build"), env.path("out/file")})) == "protected");
  }
  SECTION("another tree in place of the scanned root") {
    fs::rename(env.root, env.home / "old");
    test::write_text(env.root / "build/file", "test");
    CHECK(code(env.propose({env.path("build")})) == "changed");
  }
  SECTION("link in place of an intermediate folder") {
    fs::rename(env.root / "out", env.home / "old");
#if defined(_WIN32)
    const auto made = test::run_command(
        std::format("mklink /J {} {}", test::quoted(env.root / "out"), test::quoted(outside)));
    REQUIRE(made.exit_code == 0);
#else
    fs::create_directory_symlink(outside, env.root / "out");
#endif
    CHECK(code(env.propose({env.path("build"), env.path("out/file")})) == "protected");
    CHECK(code(env.propose({env.path("out")})) == "protected");
  }
  CHECK(env.revision() == revision);
  CHECK(env.service->delete_set(false)->members.empty());
  CHECK(test::read_text(outside / "file") == "outside");
}

}  // namespace
}  // namespace maior::server
