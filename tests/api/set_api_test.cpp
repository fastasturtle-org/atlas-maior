#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "api/api.h"
#include "api/delete_body.h"
#include "support/json_body.h"
#include "support/sample_tree.h"
#include "util/json_value.h"

namespace maior::api {
namespace {

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

// Records each set call and answers with what the test put in.
class SetBackend final : public Backend {
 public:
  [[nodiscard]] Status status() const override { return current; }
  [[nodiscard]] std::shared_ptr<const ReadyScan> ready() const override { return current.ready; }
  RescanStart start_rescan() override { return RescanStart::started; }
  bool reveal(const std::string&) override { return true; }
  [[nodiscard]] bool delete_enabled() const override { return current.delete_enabled; }
  [[nodiscard]] bool review_enabled() const override {
    return current.review_enabled || delete_enabled();
  }
  [[nodiscard]] std::optional<std::string> protection(std::string_view) const override {
    return std::nullopt;
  }
  std::expected<void, DeleteRefusal> start_delete(std::uint64_t, tree::NodeRef,
                                                  std::uint64_t) override {
    return {};
  }
  [[nodiscard]] DeleteProgress delete_progress() const override { return {}; }

  [[nodiscard]] std::expected<SetView, DeleteRefusal> delete_set(bool check) const override {
    calls.push_back(std::format("view {}", check));
    if (refusal) return std::unexpected(*refusal);
    return view;
  }
  std::expected<SetEditDone, DeleteRefusal> add_to_set(std::uint64_t scan, tree::NodeRef node,
                                                       std::uint64_t revision) override {
    CHECK(revision == 5);
    calls.push_back(std::format("add {} {}", scan, node.value()));
    if (refusal) return std::unexpected(*refusal);
    return SetEditDone{.result = SetResult::added, .absorbed = 2, .revision = 7};
  }
  std::expected<SetEditDone, DeleteRefusal> mark_drive_folder(std::uint64_t scan,
                                                              tree::NodeRef node,
                                                              std::uint64_t revision) override {
    calls.push_back(std::format("review {} {} {}", scan, node.value(), revision));
    if (refusal) return std::unexpected(*refusal);
    return SetEditDone{.result = SetResult::added, .revision = 6};
  }
  std::expected<SetEditDone, DeleteRefusal> keep_in_set(std::uint64_t scan, tree::NodeRef node,
                                                        std::uint64_t revision) override {
    CHECK(revision == 5);
    calls.push_back(std::format("keep {} {}", scan, node.value()));
    if (refusal) return std::unexpected(*refusal);
    return SetEditDone{.result = SetResult::inside, .revision = 7};
  }
  std::expected<SetRemoveDone, DeleteRefusal> remove_from_set(
      const removal::SetSelection& selection, std::uint64_t revision) override {
    CHECK(revision == 5);
    if (const auto* mask = std::get_if<removal::MemberMask>(&selection)) {
      calls.emplace_back("selection");
      if (refusal) return std::unexpected(*refusal);
      selected = mask->selected;
      return SetRemoveDone{
          .removed = static_cast<std::uint64_t>(std::count(selected.begin(), selected.end(), true)),
          .revision = 8};
    }
    const auto entries = std::get<removal::EntryNumbers>(selection);
    std::string call = "remove";
    for (const std::uint64_t entry : entries) call += std::format(" {}", entry);
    calls.push_back(std::move(call));
    if (refusal) return std::unexpected(*refusal);
    return SetRemoveDone{.removed = entries.size(), .revision = 8};
  }
  std::expected<std::uint64_t, DeleteRefusal> undo_set(std::uint64_t revision) override {
    calls.push_back(std::format("undo {}", revision));
    if (refusal) return std::unexpected(*refusal);
    return 11;
  }
  std::expected<std::uint64_t, DeleteRefusal> unkeep_in_set(std::uint64_t entry,
                                                            std::uint64_t revision) override {
    CHECK(revision == 5);
    calls.push_back(std::format("unkeep {}", entry));
    if (refusal) return std::unexpected(*refusal);
    return 9;
  }
  std::expected<std::uint64_t, DeleteRefusal> clear_set(std::uint64_t revision) override {
    CHECK(revision == 5);
    calls.push_back("clear");
    if (refusal) return std::unexpected(*refusal);
    return 10;
  }
  std::expected<void, DeleteRefusal> start_set_delete(std::uint64_t scan, std::uint64_t revision,
                                                      std::uint64_t attempt) override {
    calls.push_back(std::format("delete {} {}", scan, revision));
    if (refusal) return std::unexpected(*refusal);
    progress.attempt = attempt;
    return {};
  }
  [[nodiscard]] SetDeleteProgress set_delete_progress() const override { return progress; }

  Status current{.state = ScanState::ready, .root_path = "/r", .delete_enabled = true};
  SetView view;
  std::vector<bool> selected;
  SetDeleteProgress progress;
  std::optional<DeleteRefusal> refusal;
  mutable std::vector<std::string> calls;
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

  SetBackend backend;
  Api api;
};

using test::json;
std::string code(const Response& response) { return test::error_code(response); }

TEST_CASE("every set route answers 403 when delete is off, and reaches no call") {
  Env env;
  env.backend.current.delete_enabled = false;
  for (const auto& [method, path] :
       std::array{std::pair{"GET", "/api/v1/set"}, std::pair{"POST", "/api/v1/set/add"},
                  std::pair{"POST", "/api/v1/set/mark-drive-folder"},
                  std::pair{"POST", "/api/v1/set/keep"}, std::pair{"POST", "/api/v1/set/remove"},
                  std::pair{"POST", "/api/v1/set/unkeep"}, std::pair{"POST", "/api/v1/set/clear"},
                  std::pair{"POST", "/api/v1/set/undo"}, std::pair{"POST", "/api/v1/set/delete"},
                  std::pair{"GET", "/api/v1/set/delete"}}) {
    INFO(path);
    const Response response =
        env.call(method, path, {{"id", "1"}, {"scan", "1"}, {"entry", "1"}, {"revision", "1"}});
    CHECK(response.status == 403);
    CHECK(code(response) == "delete_off");
  }
  CHECK(env.backend.calls.empty());
}

TEST_CASE("drive folder review accepts one pinned node, with no supplied path or extra options") {
  Env env;
  env.backend.current.delete_enabled = false;
  env.backend.current.review_enabled = true;
  const std::string route = "/api/v1/set/mark-drive-folder";
  const std::vector<std::pair<std::string, std::string>> args{
      {"id", "3"}, {"scan", "2"}, {"revision", "5"}};
  CHECK(env.call("GET", route, args).status == 405);
  CHECK(env.call("POST", "/api/v1/trees/h-0000000000/set/mark-drive-folder", args).status == 404);
  CHECK(env.call("POST", route, {{"id", "3"}, {"scan", "2"}}).status == 400);
  CHECK(env.call("POST", route, {{"id", "3"}, {"revision", "5"}}).status == 400);
  CHECK(env.call("POST", route, {{"scan", "2"}, {"revision", "5"}}).status == 400);
  for (const auto* key : {"id", "scan", "revision", "path", "owner", "force", "allow_delete"}) {
    auto extra = args;
    extra.emplace_back(key, "5");
    CHECK(env.call("POST", route, extra).status == 400);
  }
  CHECK(env.backend.calls.empty());
  const Response result = env.call("POST", route, args);
  REQUIRE(result.status == 200);
  CHECK(result.body == R"({"result":"added","absorbed":0,"revision":6})");
  CHECK(env.backend.calls == std::vector<std::string>{"review 2 3 5"});
  CHECK(env.call("POST", "/api/v1/set/delete", {{"scan", "2"}, {"revision", "6"}}).status == 403);
  env.backend.refusal =
      DeleteRefusal{.error = DeleteError::protected_item, .message = "not eligible"};
  CHECK(code(env.call("POST", route, args)) == "protected");
  CHECK(code(env.call("POST", "/api/v1/set/add", args)) == "protected");
  CHECK(env.backend.calls.back() == "add 2 3");
}

TEST_CASE("a reviewed member exposes only the fact of review") {
  Env env;
  env.backend.view.members.push_back(SetMember{.entry = 1, .path = "C:/Project"});
  CHECK_FALSE(env.call("GET", "/api/v1/set").body.contains("owner_reviewed"));
  env.backend.view.members.back().owner_reviewed = true;
  const auto reply = env.call("GET", "/api/v1/set");
  REQUIRE(reply.status == 200);
  CHECK(reply.body.contains(R"("owner_reviewed":true)"));
  for (const auto* field : {"file_id", "creation_ticks", "account_sid", "owner_sid", "volume"}) {
    CHECK_FALSE(reply.body.contains(field));
  }
}

TEST_CASE("the set exposes only a flag when its marks include hard links") {
  Env env;
  CHECK_FALSE(env.call("GET", "/api/v1/set").body.contains("hard_links"));
  env.backend.view.hard_links = true;
  const auto reply = env.call("GET", "/api/v1/set");
  REQUIRE(reply.status == 200);
  CHECK(reply.body.contains(R"("hard_links":true)"));
  CHECK_FALSE(reply.body.contains("file_id"));
}

TEST_CASE("unknown set routes get 404 and reach no call") {
  Env env;
  for (const std::string path : {"/api/v1/set/", "/api/v1/setx", "/api/v1/set/delete-now",
                                 "/api/v1/set/add/", "/api/v1/set/Add", "/api/v1/sets"}) {
    INFO(path);
    for (const std::string method : {"GET", "POST"}) {
      const Response response = env.call(method, path, {{"id", "1"}, {"scan", "1"}});
      CHECK(response.status == 404);
    }
  }
  CHECK(env.call("GET", "/api/v1/set/add", {{"id", "1"}, {"scan", "1"}}).status == 405);
  CHECK(env.call("POST", "/api/v1/set").status == 405);
  CHECK(env.backend.calls.empty());
}

TEST_CASE("set edits require the displayed revision") {
  Env env;
  for (const std::string action : {"add", "keep", "remove", "unkeep", "clear"}) {
    const auto path = "/api/v1/set/" + action;
    CHECK(env.call("POST", path, {{"id", "3"}, {"scan", "2"}, {"entry", "1"}}).status == 400);
  }
  CHECK(env.backend.calls.empty());
}

TEST_CASE("set changes take node and scan, or an entry; never a path") {
  Env env;
  const Response added =
      env.call("POST", "/api/v1/set/add", {{"revision", "5"}, {"id", "3"}, {"scan", "2"}});
  CHECK(added.status == 200);
  CHECK(added.body == R"({"result":"added","absorbed":2,"revision":7})");
  CHECK(
      env.call("POST", "/api/v1/set/keep", {{"revision", "5"}, {"id", "4"}, {"scan", "2"}}).body ==
      R"({"result":"inside","absorbed":0,"revision":7})");
  CHECK(env.call("POST", "/api/v1/set/remove", {{"revision", "5"}, {"entry", "5"}}).body ==
        R"({"removed":1,"revision":8})");
  CHECK(env.call("POST", "/api/v1/set/unkeep", {{"revision", "5"}, {"entry", "6"}}).body ==
        R"({"revision":9})");
  CHECK(env.call("POST", "/api/v1/set/clear", {{"revision", "5"}}).body == R"({"revision":10})");
  const Response started =
      env.call("POST", "/api/v1/set/delete", {{"scan", "2"}, {"revision", "5"}});
  CHECK(started.status == 202);
  CHECK(env.backend.calls == std::vector<std::string>{"add 2 3", "keep 2 4", "remove 5", "unkeep 6",
                                                      "clear", "delete 2 5"});
  env.backend.calls.clear();
  for (const auto& params : std::vector<std::vector<std::pair<std::string, std::string>>>{
           {{"id", "3"}},
           {{"scan", "2"}},
           {{"path", "/r/a"}, {"scan", "2"}},
           {{"id", "x"}, {"scan", "2"}}}) {
    auto wrong = params;
    wrong.emplace_back("revision", "5");
    CHECK(env.call("POST", "/api/v1/set/add", wrong).status == 400);
    CHECK(env.call("POST", "/api/v1/set/keep", wrong).status == 400);
  }
  CHECK(env.call("POST", "/api/v1/set/remove", {{"revision", "5"}, {"path", "/r/a"}}).status ==
        400);
  CHECK(env.call("POST", "/api/v1/set/remove", {{"revision", "5"}, {"entry", "0"}}).status == 400);
  CHECK(env.call("POST", "/api/v1/set/unkeep").status == 400);
  CHECK(env.call("POST", "/api/v1/set/delete").status == 400);
  CHECK(env.backend.calls.empty());
}

TEST_CASE("set/delete takes exactly one scan id and one reviewed revision") {
  Env env;
  for (const auto& params : std::vector<std::vector<std::pair<std::string, std::string>>>{
           {{"scan", "2"}},
           {{"revision", "5"}},
           {{"scan", "2"}, {"revision", ""}},
           {{"scan", "2"}, {"revision", "-1"}},
           {{"scan", "2"}, {"revision", "5"}, {"revision", "6"}},
           {{"scan", "2"}, {"revision", "5"}, {"attempt", "0"}},
           {{"scan", "2"}, {"revision", "5"}, {"attempt", "6"}, {"attempt", "7"}},
           {{"scan", "2"}, {"revision", "5"}, {"attempt", "6"}, {"confirm", "1"}},
           {{"scan", "2"}, {"revision", "5"}, {"confirm", "1"}}}) {
    const auto result = env.call("POST", "/api/v1/set/delete", params);
    CHECK(result.status == 400);
    CHECK(code(result) == "bad_parameter");
  }
  CHECK(env.backend.calls.empty());
  const std::string path = "/api/v1/set/delete";
  CHECK(env.call("POST", path, {{"scan", "2"}, {"revision", "5"}, {"attempt", "83"}}).status ==
        202);
  CHECK(env.backend.calls == std::vector<std::string>{"delete 2 5"});
  env.backend.progress.state = DeleteState::cancelled;
  const auto progress = json(env.call("GET", path));
  REQUIRE(progress.find("attempt"));
  CHECK(progress.find("attempt")->number()->count == 83);
  CHECK_FALSE(progress.find("busy"));
}

TEST_CASE("only public review fields cross the local session boundary") {
  SetBackend backend;
  SetView review{.scan_id = 7, .revision = 3, .hard_links = true, .warnings = {"fixture warning"}};
  const auto public_body = set_body(backend, review);
  const auto envelope = parse_json(R"({"instance":"private","results":[],"token":"private",)" +
                                   public_body.substr(1));
  REQUIRE(envelope);
  JsonWriter writer(JsonWriter::Style::compact);
  writer.begin_object();
  REQUIRE(copy_set_fields(writer, *envelope));
  writer.end_object();
  CHECK(writer.text() == public_body);
  const auto incomplete = parse_json(R"({"members":[],"revision":3})");
  REQUIRE(incomplete);
  JsonWriter rejected;
  rejected.begin_object();
  CHECK_FALSE(copy_set_fields(rejected, *incomplete));
}

TEST_CASE("set/remove takes 1 to 1000 entries as one call") {
  Env env;
  const Response removed =
      env.call("POST", "/api/v1/set/remove", {{"revision", "5"}, {"entry", "3,5,9,5"}});
  CHECK(removed.status == 200);
  CHECK(removed.body == R"({"removed":3,"revision":8})");
  std::string most = "1";
  for (int entry = 2; entry <= 1000; ++entry) most += std::format(",{}", entry);
  CHECK(env.call("POST", "/api/v1/set/remove", {{"revision", "5"}, {"entry", most}}).status == 200);
  CHECK(env.backend.calls.size() == 2);
  env.backend.calls.clear();
  for (const std::string& bad : std::vector<std::string>{"", ",", "1,", ",1", "1,,2", "1, 2", "0",
                                                         "1,0", "-1", "1;2", "x", most + ",1001"}) {
    INFO(bad);
    CHECK(env.call("POST", "/api/v1/set/remove", {{"revision", "5"}, {"entry", bad}}).status ==
          400);
  }
  CHECK(env.backend.calls.empty());
}

TEST_CASE("set/remove accepts exactly one revision and one selection or entry") {
  Env env;
  const std::string path = "/api/v1/set/remove";
  for (const auto& params : std::vector<std::vector<std::pair<std::string, std::string>>>{
           {{"revision", "5"}},
           {{"selection", "1-1"}},
           {{"entry", "2"}},
           {{"entry", "2"}, {"selection", "1-1"}},
           {{"revision", "5"}, {"selection", "1-1"}, {"entry", "1"}},
           {{"revision", "5"}, {"selection", "1-1"}, {"selection", "1-1"}},
           {{"revision", "5"}, {"selection", "2-1"}, {"selection", "2-2"}},
           {{"revision", "5"}, {"entry", "1"}, {"entry", "2"}},
           {{"revision", "5"}, {"revision", "5"}, {"selection", "1-1"}},
           {{"revision", "5"}, {"revision", "6"}, {"selection", "1-1"}},
           {{"revision", "5"}, {"revision", "6"}, {"entry", "1"}},
           {{"revision", "5"}, {"selection", "1-1"}, {"other", "1"}},
           {{"revision", "5"}, {"entry", "1"}, {"other", "1"}},
           {{"revision", ""}, {"selection", "1-1"}}}) {
    const auto response = env.call("POST", path, params);
    CHECK(response.status == 400);
    CHECK(code(response) == "bad_parameter");
  }
  const std::string too_many = "10001-" + std::string(2500, 'f') + "1";
  const std::vector<std::string> invalid{
      "",     "-",    "-1",  "1-",    "1",    "0-0",  "0-1",  "01-1",   "+1-1",
      "1-0",  "1-2",  "1-f", "2-4",   "3-8",  "4-01", "4-F",  "4-g",    "4- ",
      " 4-f", "4--f", "5-9", "5-900", "5-00", "5-92", "8-0F", too_many, "18446744073709551616-1"};
  for (const auto& bad : invalid) {
    INFO(bad);
    const auto response = env.call("POST", path, {{"revision", "5"}, {"selection", bad}});
    CHECK(response.status == 400);
    CHECK(code(response) == "bad_parameter");
  }
  CHECK(env.backend.calls.empty());
}

TEST_CASE("set/remove decodes low bits first in one review-only request") {
  Env env;
  env.backend.current.delete_enabled = false;
  env.backend.current.review_enabled = true;
  const auto remove = [&](std::string value) {
    return env.call("POST", "/api/v1/set/remove", {{"selection", value}, {"revision", "5"}});
  };
  CHECK(remove("5-91").body == R"({"removed":3,"revision":8})");
  CHECK(env.backend.selected == std::vector<bool>{true, false, false, true, true});
  CHECK(remove("1-1").body == R"({"removed":1,"revision":8})");
  CHECK(remove("1000-" + std::string(250, 'f')).body == R"({"removed":1000,"revision":8})");
  CHECK(remove("1001-" + std::string(250, 'f') + "1").body == R"({"removed":1001,"revision":8})");
  CHECK(remove("10000-" + std::string(2500, 'f')).body == R"({"removed":10000,"revision":8})");
  CHECK(env.backend.selected.size() == 10000);
  CHECK(env.backend.calls == std::vector<std::string>(5, "selection"));
  env.backend.refusal = DeleteRefusal{.error = DeleteError::stale_revision, .message = "changed"};
  const auto stale = remove("4-f");
  CHECK(stale.status == 409);
  CHECK(code(stale) == "stale_revision");
  env.backend.current.review_enabled = false;
  CHECK(remove("4-f").status == 403);
  CHECK(env.backend.calls.size() == 6);
}

TEST_CASE("set/undo takes the revision and nothing else") {
  Env env;
  const Response undone = env.call("POST", "/api/v1/set/undo", {{"revision", "10"}});
  CHECK(undone.status == 200);
  CHECK(undone.body == R"({"revision":11})");
  CHECK(env.backend.calls == std::vector<std::string>{"undo 10"});
  env.backend.calls.clear();
  CHECK(env.call("POST", "/api/v1/set/undo").status == 400);
  CHECK(env.call("POST", "/api/v1/set/undo", {{"revision", "x"}}).status == 400);
  CHECK(env.call("GET", "/api/v1/set/undo", {{"revision", "10"}}).status == 405);
  CHECK(env.backend.calls.empty());
  for (const auto& [kind, name] :
       std::array{std::pair{DeleteError::stale_revision, "stale_revision"},
                  std::pair{DeleteError::nothing_to_undo, "nothing_to_undo"},
                  std::pair{DeleteError::delete_running, "delete_running"}}) {
    env.backend.refusal = DeleteRefusal{.error = kind, .message = "why"};
    const Response refused = env.call("POST", "/api/v1/set/undo", {{"revision", "10"}});
    CHECK(refused.status == 409);
    CHECK(code(refused) == name);
  }
}

TEST_CASE("each refusal of a set call has its status and code") {
  Env env;
  const std::array cases{
      std::tuple{DeleteError::delete_running, 409, "delete_running"},
      std::tuple{DeleteError::scan_running, 409, "scan_running"},
      std::tuple{DeleteError::not_ready, 503, "not_ready"},
      std::tuple{DeleteError::stale_scan, 409, "stale_scan"},
      std::tuple{DeleteError::not_found, 404, "not_found"},
      std::tuple{DeleteError::protected_item, 409, "protected"},
      std::tuple{DeleteError::changed, 409, "changed"},
      std::tuple{DeleteError::not_in_set, 409, "not_in_set"},
      std::tuple{DeleteError::set_full, 409, "set_full"},
      std::tuple{DeleteError::set_empty, 409, "set_empty"},
      std::tuple{DeleteError::stale_revision, 409, "stale_revision"},
      std::tuple{DeleteError::set_unavailable, 503, "set_unavailable"},
  };
  for (const auto& [kind, status, name] : cases) {
    INFO(name);
    env.backend.refusal = DeleteRefusal{.error = kind, .message = "why", .scan_id = 5};
    for (const std::string path : {"/api/v1/set/add", "/api/v1/set/delete"}) {
      std::vector<std::pair<std::string, std::string>> params{{"revision", "5"}, {"scan", "4"}};
      if (path.ends_with("/add")) params.emplace_back("id", "2");
      const Response response = env.call("POST", path, params);
      CHECK(response.status == status);
      CHECK(code(response) == name);
    }
  }
  env.backend.refusal = DeleteRefusal{.error = DeleteError::stale_scan, .scan_id = 5};
  CHECK(json(env.call("POST", "/api/v1/set/add", {{"revision", "5"}, {"id", "2"}, {"scan", "4"}}))
            .find("scan_id")
            ->number()
            ->count == 5);
}

TEST_CASE("the set body") {
  Env env;
  env.backend.view = SetView{
      .scan_id = 3,
      .revision = 12,
      .present = 1,
      .allocated = 900,
      .files = 4,
      .kept = 1,
      .members = {SetMember{.entry = 1,
                            .path = "/r/a",
                            .node = tree::NodeRef(2),
                            .dir = true,
                            .allocated = 900,
                            .files = 4,
                            .kept_allocated = 100,
                            .changed = "a changed since the scan; rescan first",
                            .kept = {SetKept{.entry = 2,
                                             .path = "/r/a/k",
                                             .node = tree::NodeRef(7),
                                             .allocated = 100,
                                             .files = 1}}},
                  SetMember{.entry = 3, .path = "/r/gone"}},
  };
  const Response response = env.call("GET", "/api/v1/set", {{"check", "1"}});
  CHECK(response.status == 200);
  CHECK(response.body ==
        R"({"scan_id":3,"revision":12,"places":2,"present":1,"allocated":900,"files":4,"kept":1,)"
        R"("members":[{"entry":1,"path":"/r/a","id":2,"kind":1,"allocated":900,"files":4,)"
        R"("kept_allocated":100,"changed":"a changed since the scan; rescan first","rule":null,)"
        R"("kept":[{"entry":2,"path":"/r/a/k","id":7,"allocated":100,"files":1,"changed":null,)"
        R"("unsure":null}]},)"
        R"({"entry":3,"path":"/r/gone","id":null,"kind":null,"allocated":0,"files":0,)"
        R"("kept_allocated":0,"changed":null,"rule":null,"kept":[]}],"warnings":[]})");
  CHECK(env.backend.calls == std::vector<std::string>{"view true"});
  CHECK(env.call("GET", "/api/v1/set", {{"check", "2"}}).status == 400);
  env.backend.view = {};
  CHECK(json(env.call("GET", "/api/v1/set")).find("scan_id")->is_null());
}

TEST_CASE("the progress of a set delete") {
  Env env;
  CHECK(env.call("GET", "/api/v1/set/delete").body ==
        R"({"state":"idle","scan_id":null,"total":{"places":0,"files":0,"bytes":0},)"
        R"("removed":{"files":0,"bytes":0},"current":null,"members":[],"errors":0,)"
        R"("causes":{"permission_denied":0,"locked":0,"other":0},)"
        R"("problem":null,"log_error":null,"result":null,"rescan":false,"elapsed_ms":0})");
  env.backend.progress = SetDeleteProgress{
      .state = DeleteState::done,
      .scan_id = 3,
      .total_files = 5,
      .total_bytes = 700,
      .members = {MemberProgress{.path = "/r/a",
                                 .state = MemberState::removed,
                                 .estimate_files = 4,
                                 .estimate_bytes = 600,
                                 .removed_files = 4,
                                 .removed_bytes = 640},
                  MemberProgress{.path = "/r/b",
                                 .state = MemberState::skipped,
                                 .reason = "b changed since the scan; rescan first",
                                 .estimate_files = 1,
                                 .estimate_bytes = 100}},
      .new_scan_id = 4,
      .elapsed_ms = 30,
  };
  CHECK(
      env.call("GET", "/api/v1/set/delete").body ==
      R"({"state":"done","scan_id":3,"total":{"places":2,"files":5,"bytes":700},)"
      R"("removed":{"files":4,"bytes":640},"current":null,"members":[)"
      R"({"path":"/r/a","state":"removed","reason":null,"estimate":{"files":4,"bytes":600},)"
      R"("removed":{"files":4,"bytes":640},"errors":0,"causes":{"permission_denied":0,"locked":0,"other":0},"messages":[]},)"
      R"({"path":"/r/b","state":"skipped","reason":"b changed since the scan; rescan first",)"
      R"("estimate":{"files":1,"bytes":100},"removed":{"files":0,"bytes":0},"errors":0,)"
      R"("causes":{"permission_denied":0,"locked":0,"other":0},"messages":[]}],"errors":0,"causes":{"permission_denied":0,"locked":0,"other":0},"problem":null,"log_error":null,"result":{"scan_id":4},"rescan":false,"elapsed_ms":30})");
}

TEST_CASE("status carries the revision and the size of the set") {
  Env env;
  env.backend.current.set = SetSummary{.revision = 44, .places = 3};
  env.backend.current.set_delete_state = DeleteState::removing;
  const JsonValue status = json(env.call("GET", "/api/v1/status"));
  CHECK(status.find("set")->find("revision")->number()->count == 44);
  CHECK(status.find("set")->find("places")->number()->count == 3);
  CHECK(*status.find("set_delete_state")->string() == "removing");
}

}  // namespace
}  // namespace maior::api
