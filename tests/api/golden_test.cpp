// The exact body of each route on a fixed tree and fixed backend state.
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "api/api.h"
#include "support/sample_tree.h"

namespace maior::api {
namespace {

using tree::NodeRef;

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

// The node of a/empty: a folder on another file system that the scan did not enter.
NodeRef empty_folder() {
  const tree::Tree tree = test::sample_tree();
  return test::find_child(tree, test::find_child(tree, tree::kRoot, "a"), "empty");
}

class GoldenBackend final : public Backend {
 public:
  GoldenBackend() {
    scan_ = std::make_shared<const ReadyScan>(ReadyScan{
        .id = 7,
        .tree = std::make_shared<const tree::Tree>(test::sample_tree()),
        .stats = {.files = 4,
                  .dirs = 4,
                  .allocated = 1450,
                  .logical = 391,
                  .errors = 1,
                  .elapsed_ms = 120,
                  .finished_unix_ms = 1'000'000'000},
        .not_entered = {empty_folder()},
    });
    rules_ = std::make_shared<const RulesState>(RulesState{.revision = 3});
  }

  [[nodiscard]] Status status() const override {
    return Status{
        .state = ScanState::scanning,
        .root_path = "/r",
        .ready = scan_,
        .scanning =
            Progress{.files = 10,
                     .dirs = 2,
                     .allocated = 4096,
                     .elapsed_ms = 33,
                     .expected = ExpectedItems{.items = 99, .source = ExpectedSource::volume}},
        .volume = Volume{.total = 1000, .free = 400},
        .delete_enabled = true,
        .delete_state = DeleteState::done,
        .set = SetSummary{.revision = 5, .places = 2},
        .set_delete_state = DeleteState::removing,
        .rules = RulesSummary{.revision = 3, .phase = RulesPhase::matching, .errors = 1},
    };
  }
  [[nodiscard]] std::shared_ptr<const ReadyScan> ready() const override { return scan_; }
  RescanStart start_rescan() override { return RescanStart::delete_running; }
  bool cancel_scan() override { return true; }
  bool reveal(const std::string&) override { return false; }
  [[nodiscard]] bool delete_enabled() const override { return true; }
  [[nodiscard]] std::optional<std::string> protection(std::string_view path) const override {
    if (path == "/r") return "the scanned folder";
    return std::nullopt;
  }
  std::expected<void, DeleteRefusal> start_delete(std::uint64_t, NodeRef, std::uint64_t) override {
    return std::unexpected(DeleteRefusal{.error = DeleteError::protected_item, .message = "no"});
  }
  [[nodiscard]] DeleteProgress delete_progress() const override {
    return DeleteProgress{.state = DeleteState::done,
                          .scan_id = 7,
                          .node = NodeRef(1),
                          .path = "/r/a",
                          .total_files = 2,
                          .total_bytes = 400,
                          .removed_files = 1,
                          .removed_bytes = 100,
                          .errors = 1,
                          .locked = 1,
                          .messages = {"y: busy"},
                          .log_error = "disk full",
                          .new_scan_id = 8,
                          .parent = NodeRef(0),
                          .rescan = true,
                          .elapsed_ms = 12};
  }
  [[nodiscard]] std::expected<SetView, DeleteRefusal> delete_set(bool check) const override {
    SetView view{
        .scan_id = 7, .revision = 5, .present = 1, .allocated = 300, .files = 1, .kept = 1};
    view.members.push_back(SetMember{
        .entry = 1,
        .path = "/r/a",
        .node = NodeRef(1),
        .dir = true,
        .allocated = 300,
        .files = 1,
        .kept_allocated = 100,
        .changed = check ? std::optional<std::string>("moved") : std::nullopt,
        .kept = {SetKept{.entry = 2,
                         .path = "/r/a/x",
                         .node = NodeRef(5),
                         .allocated = 100,
                         .files = 1,
                         .changed = check ? std::optional<std::string>("renamed") : std::nullopt,
                         .unsure = check ? std::optional<std::string>("odd") : std::nullopt}}});
    view.members.push_back(SetMember{.entry = 3, .path = "/r/gone"});
    return view;
  }
  [[nodiscard]] std::expected<SetEditDone, DeleteRefusal> add_to_set(std::uint64_t, NodeRef,
                                                                     std::uint64_t) override {
    return SetEditDone{.result = SetResult::inside, .absorbed = 2, .revision = 6};
  }
  [[nodiscard]] std::expected<SetEditDone, DeleteRefusal> keep_in_set(std::uint64_t, NodeRef,
                                                                      std::uint64_t) override {
    return std::unexpected(DeleteRefusal{.error = DeleteError::stale_scan, .scan_id = 7});
  }
  [[nodiscard]] std::expected<SetRemoveDone, DeleteRefusal> remove_from_set(
      const removal::SetSelection& selection, std::uint64_t) override {
    const auto entries = std::get<removal::EntryNumbers>(selection);
    return SetRemoveDone{.removed = entries.size(), .revision = 9};
  }
  [[nodiscard]] std::expected<std::uint64_t, DeleteRefusal> undo_set(std::uint64_t) override {
    return std::unexpected(DeleteRefusal{.error = DeleteError::nothing_to_undo,
                                         .message = "no change to the To delete list to undo"});
  }
  [[nodiscard]] std::expected<std::uint64_t, DeleteRefusal> clear_set(std::uint64_t) override {
    return std::unexpected(DeleteRefusal{.error = DeleteError::set_empty, .message = "empty"});
  }
  [[nodiscard]] SetDeleteProgress set_delete_progress() const override {
    return SetDeleteProgress{.state = DeleteState::removing,
                             .scan_id = 7,
                             .total_files = 3,
                             .total_bytes = 1300,
                             .current = 1,
                             .members = {MemberProgress{.path = "/r/a",
                                                        .state = MemberState::skipped,
                                                        .reason = "changed",
                                                        .estimate_files = 2,
                                                        .estimate_bytes = 400},
                                         MemberProgress{.path = "/r/b",
                                                        .state = MemberState::removing,
                                                        .estimate_files = 1,
                                                        .estimate_bytes = 1000,
                                                        .removed_files = 1,
                                                        .removed_bytes = 1000,
                                                        .errors = 3,
                                                        .denied = 2,
                                                        .messages = {"w: busy"}}},
                             .errors = 3,
                             .denied = 2,
                             .elapsed_ms = 50};
  }
  [[nodiscard]] std::shared_ptr<const RulesState> rules_state() const override { return rules_; }
  [[nodiscard]] std::expected<std::uint64_t, RulesRefusal> set_rule_off(std::string_view,
                                                                        bool) override {
    return std::unexpected(RulesRefusal{.error = RulesError::not_found, .message = "no such rule"});
  }
  std::uint64_t reload_rules() override { return 4; }

 private:
  std::shared_ptr<const ReadyScan> scan_;
  std::shared_ptr<const RulesState> rules_;
};

constexpr std::array kAssets{Asset{"index.html", "<!doctype html><title>t</title>"}};

struct Golden {
  std::string_view method;
  std::string_view path;
  std::vector<std::pair<std::string, std::string>> params;
  int status;
  std::string_view body;
};

TEST_CASE("each route gives the same bytes as before") {
  GoldenBackend backend;
  const Api api(backend, AccessRules{.token = std::string(kToken), .port = kPort}, kAssets, nullptr,
                "map-1");
  const std::vector<Golden>
      cases{
          {"GET",
           "/api/v1/status",
           {},
           200,
           R"json({"state":"scanning","root_path":"/r","scan_id":7,)json"
           R"json("scanning":{"files":10,"dirs":2,"allocated":4096,"elapsed_ms":33,"expected":{"items":99,"source":"volume"},"map":null},"ready":{"files":4,"dirs":4,"allocated":1450,"logical":391,"errors":1,"elapsed_ms":120,"finished_unix_ms":1000000000,"not_entered":{"count":1,"items":[{"id":7,"path":"/r/a/empty"}]}},"error":null,"cancelled":false,"volume":{"total":1000,"free":400},"build":"3753e59b7023eeef","map_instance":"map-1",)json"
           R"json("reveal_enabled":true,"delete_enabled":true,"review_enabled":true,"delete_state":"done","set":{"revision":5,"places":2},"set_delete_state":"removing","rules":{"revision":3,"state":"matching","errors":1},"shape":null,"last_scan_saved":false,"ssh_sources":false})json"},
          {"GET",
           "/api/v1/groups",
           {},
           200,
           R"json({"groups":[{"id":0,"name":"other"},{"id":1,"name":"images"},{"id":2,"name":"audio and video"},{"id":3,"name":"archives"},{"id":4,"name":"documents"},{"id":5,"name":"source code"},{"id":6,"name":"build output"},{"id":7,"name":"applications and binaries"},{"id":8,"name":"disk images and VM"},{"id":9,"name":"data and databases"},{"id":10,"name":"caches and indexes"},{"id":11,"name":"packages and dependencies"}]})json"},
          {"POST",
           "/api/v1/rescan",
           {},
           409,
           R"json({"error":"delete_running","message":"a delete is running; wait for it to finish"})json"},
          {"POST", "/api/v1/cache/forget", {}, 204, ""},
          {"GET",
           "/api/v1/shape",
           {{"w", "100"}, {"h", "50"}},
           404,
           R"json({"error":"no_shape","message":"no shape of the last scan"})json"},
          {"POST", "/api/v1/scan/cancel", {}, 202, R"json({"stopping":true})json"},
          {"GET",
           "/api/v1/node",
           {{"id", "1"}},
           200,
           R"json({"scan_id":7,"id":1,"name":"b","path":"/r/b","kind":1,"allocated":1000,"logical":1,"files":1,"dirs":0,"created":50,"modified":80,"deletable":true,"protected":null,)json"
           R"json("ancestors":[{"id":0,"name":"/r"}],"rules_state":"matching","rule":null,"inside":null,"places":[]})json"},
          {"GET",
           "/api/v1/node",
           {{"id", "0"}},
           200,
           R"json({"scan_id":7,"id":0,"name":"/r","path":"/r","kind":1,"allocated":1450,"logical":391,"files":4,"dirs":3,"created":1,"modified":300,"deletable":false,"protected":"the scanned folder","ancestors":[],"rules_state":"matching","rule":null,"inside":null,"places":[]})json"},
          {"GET",
           "/api/v1/node",
           {{"id", "7"}},
           200,
           R"json({"scan_id":7,"id":7,"name":"empty","path":"/r/a/empty","kind":1,"allocated":0,"logical":0,"files":0,"dirs":0,"created":40,"modified":700,"not_entered":true,"deletable":false,"protected":"a mount point of another file system","ancestors":[{"id":0,"name":"/r"},{"id":2,"name":"a"}],"rules_state":"matching","rule":null,"inside":null,"places":[]})json"},
          {"GET", "/api/v1/children", {{"id", "2"}}, 200, R"json({"scan_id":7,"id":2,"total":3,"offset":0,"items":[{"id":5,"name":"y","kind":0,"allocated":300,"logical":250,"files":1,"created":30,"modified":300,"group":0,"deletable":true},{"id":6,"name":"x","kind":0,"allocated":100,"logical":90,"files":1,"created":20,"modified":100,"group":0,"deletable":true},{"id":7,"name":"empty","kind":1,"allocated":0,"logical":0,"files":0,"created":40,"modified":700,"group":-1,"not_entered":true,"deletable":false,"protected":"a mount point of another file system"}]})json"},
          {"GET",
           "/api/v1/node",
           {{"id", "99"}},
           404,
           R"json({"error":"not_found","message":"no such item"})json"},
          {"GET",
           "/api/v1/node",
           {{"id", "x"}},
           400,
           R"json({"error":"bad_parameter","message":"'id' must be a whole number from 0 to 4294967294"})json"},
          {"GET",
           "/api/v1/children",
           {{"id", "0"}},
           200,
           R"json({"scan_id":7,"id":0,"total":3,"offset":0,"items":[{"id":1,"name":"b","kind":1,"allocated":1000,"logical":1,"files":1,"created":50,"modified":80,"group":-1,"deletable":true},{"id":2,"name":"a","kind":1,"allocated":400,"logical":340,"files":2,"created":10,"modified":300,"group":-1,"deletable":true},{"id":3,"name":"z","kind":0,"allocated":50,"logical":50,"files":1,"created":null,"modified":null,"group":0,"deletable":true}]})json"},
          {"GET",
           "/api/v1/children",
           {{"id", "1"}, {"metric", "logical"}, {"offset", "1"}, {"limit", "1"}},
           200,
           R"json({"scan_id":7,"id":1,"total":1,"offset":1,"items":[]})json"},
          {"GET",
           "/api/v1/children",
           {{"id", "0"}, {"metric", "dirs"}},
           400,
           R"json({"error":"bad_parameter","message":"'metric' must be allocated, logical or files"})json"},
          {"GET",
           "/api/v1/treemap",
           {{"id", "0"},
            {"w", "800"},
            {"h", "600.5"},
            {"min_px", "0"},
            {"collapse", "1"},
            {"label_w", "40"},
            {"label_h", "16"}},
           200,
           R"json({"scan_id":7,"id":0,"w":800,"h":600.5,"truncated":false,"rects":[[0,-1,0,1,-1,0,0,800,600.5,1],[1,0,1,1,-1,0,0,551.7,600.5,1],[4,1,2,0,0,0,0,551.7,600.5,1],[2,0,1,1,-1,551.7,0,248.3,533.8,1],[5,2,2,0,0,551.7,0,248.3,400.3,1],[6,2,2,0,0,551.7,400.3,248.3,133.5,1],[3,0,1,0,0,551.7,533.8,248.3,66.7,-1]],"labels":{"0":"/r","1":"b","4":"w","2":"a","5":"y","6":"x","3":"z"},"values":{"0":1450,"1":1000,"4":1000,"2":400,"5":300,"6":100,"3":50},"chains":{}})json"},
          {"GET",
           "/api/v1/treemap",
           {{"id", "0"}, {"w", "100"}, {"h", "50"}, {"metric", "files"}, {"max_rects", "4"}},
           200,
           R"json({"scan_id":7,"id":0,"w":100,"h":50,"truncated":true,"rects":[[0,-1,0,1,-1,0,0,100,50,1],[2,0,1,1,-1,0,0,50,50,1],[1,0,1,1,-1,50,0,50,25,1],[3,0,1,0,0,50,25,50,25,-1]],"labels":{},"values":{},"chains":{}})json"},
          {"GET",
           "/api/v1/treemap",
           {{"id", "0"}, {"w", "100"}, {"h", "50"}, {"scan", "6"}},
           409,
           R"json({"error":"stale_scan","message":"the last scan is gone; reload","scan_id":7})json"},
          {"GET",
           "/api/v1/resolve",
           {{"path", "/r/a/y"}},
           200,
           R"json({"scan_id":7,"id":5,"name":"y","path":"/r/a/y","kind":0,"allocated":300,"logical":250,"files":1,"dirs":0,"created":30,"modified":300,"deletable":true,"protected":null,"ancestors":[{"id":0,"name":"/r"},{"id":2,"name":"a"}],"rules_state":"matching","rule":null,"inside":null,"places":[]})json"},
          {"GET", "/api/v1/breakdown", {{"id", "0"}}, 200, R"json({"scan_id":7,"id":0,"groups":[{"group":0,"allocated":1450,"logical":391,"files":4},{"group":1,"allocated":0,"logical":0,"files":0},{"group":2,"allocated":0,"logical":0,"files":0},{"group":3,"allocated":0,"logical":0,"files":0},{"group":4,"allocated":0,"logical":0,"files":0},{"group":5,"allocated":0,"logical":0,"files":0},{"group":6,"allocated":0,"logical":0,"files":0},{"group":7,"allocated":0,"logical":0,"files":0},{"group":8,"allocated":0,"logical":0,"files":0},{"group":9,"allocated":0,"logical":0,"files":0},{"group":10,"allocated":0,"logical":0,"files":0},{"group":11,"allocated":0,"logical":0,"files":0}],"ages":[{"age":0,"allocated":0,"logical":0,"files":0},{"age":1,"allocated":1400,"logical":341,"files":3},{"age":2,"allocated":0,"logical":0,"files":0},{"age":3,"allocated":0,"logical":0,"files":0},{"age":4,"allocated":0,"logical":0,"files":0},{"age":5,"allocated":0,"logical":0,"files":0},{"age":-1,"allocated":50,"logical":50,"files":1}]})json"},
          {"GET",
           "/api/v1/search",
           {{"q", "em"}},
           200,
           R"json({"scan_id":7,"total":1,"truncated":false,"items":[{"id":7,"name":"empty","kind":1,"parent_id":2,"parent_path":"/r/a","allocated":0,"modified":700}]})json"},
          {"POST",
           "/api/v1/reveal",
           {{"id", "1"}},
           500,
           R"json({"error":"reveal_failed","message":"Finder could not show the path"})json"},
          {"POST",
           "/api/v1/delete",
           {{"id", "1"}, {"scan", "7"}},
           409,
           R"json({"error":"protected","message":"no"})json"},
          {"GET",
           "/api/v1/delete",
           {},
           200,
           R"json({"state":"done","id":1,"scan_id":7,"path":"/r/a","total":{"files":2,"bytes":400},"removed":{"files":1,"bytes":100},"current":null,"errors":1,"causes":{"permission_denied":0,"locked":1,"other":0},"messages":["y: busy"],"problem":null,"log_error":"disk full","result":{"scan_id":8,"parent_id":0},"rescan":true,"elapsed_ms":12})json"},
          {"GET",
           "/api/v1/set",
           {},
           200,
           R"json({"scan_id":7,"revision":5,"places":2,"present":1,"allocated":300,"files":1,"kept":1,"members":[{"entry":1,"path":"/r/a","id":1,"kind":1,"allocated":300,"files":1,"kept_allocated":100,"changed":null,"rule":null,"kept":[{"entry":2,"path":"/r/a/x","id":5,"allocated":100,"files":1,"changed":null,"unsure":null}]},{"entry":3,"path":"/r/gone","id":null,"kind":null,"allocated":0,"files":0,"kept_allocated":0,"changed":null,"rule":null,"kept":[]}],"warnings":[]})json"},
          {"GET",
           "/api/v1/set",
           {{"check", "1"}},
           200,
           R"json({"scan_id":7,"revision":5,"places":2,"present":1,"allocated":300,"files":1,"kept":1,"members":[{"entry":1,"path":"/r/a","id":1,"kind":1,"allocated":300,"files":1,"kept_allocated":100,"changed":"moved","rule":null,"kept":[{"entry":2,"path":"/r/a/x","id":5,"allocated":100,"files":1,"changed":"renamed","unsure":"odd"}]},{"entry":3,"path":"/r/gone","id":null,"kind":null,"allocated":0,"files":0,"kept_allocated":0,"changed":null,"rule":null,"kept":[]}],"warnings":[]})json"},
          {"POST",
           "/api/v1/set/add",
           {{"revision", "5"}, {"id", "1"}, {"scan", "7"}},
           200,
           R"json({"result":"inside","absorbed":2,"revision":6})json"},
          {"POST",
           "/api/v1/set/keep",
           {{"revision", "5"}, {"id", "1"}, {"scan", "7"}},
           409,
           R"json({"error":"stale_scan","message":"the last scan is gone; reload","scan_id":7})json"},
          {"POST",
           "/api/v1/set/remove",
           {{"revision", "5"}, {"entry", "1,4"}},
           200,
           R"json({"removed":2,"revision":9})json"},
          {"POST",
           "/api/v1/set/undo",
           {{"revision", "9"}},
           409,
           R"json({"error":"nothing_to_undo","message":"no change to the To delete list to undo"})json"},
          {"POST",
           "/api/v1/set/unkeep",
           {{"revision", "5"}, {"entry", "1"}},
           403,
           R"json({"error":"delete_off","message":"delete is off; start maior with --allow-delete"})json"},
          {"POST",
           "/api/v1/set/clear",
           {{"revision", "5"}},
           409,
           R"json({"error":"set_empty","message":"empty"})json"},
          {"POST",
           "/api/v1/set/delete",
           {{"scan", "7"}, {"revision", "5"}},
           403,
           R"json({"error":"delete_off","message":"delete is off; start maior with --allow-delete"})json"},
          {"GET",
           "/api/v1/set/delete",
           {},
           200,
           R"json({"state":"removing","scan_id":7,"total":{"places":2,"files":3,"bytes":1300},"removed":{"files":1,"bytes":1000},"current":1,"members":[{"path":"/r/a","state":"skipped","reason":"changed","estimate":{"files":2,"bytes":400},"removed":{"files":0,"bytes":0},"errors":0,"causes":{"permission_denied":0,"locked":0,"other":0},"messages":[]},{"path":"/r/b","state":"removing","reason":null,"estimate":{"files":1,"bytes":1000},"removed":{"files":1,"bytes":1000},"errors":3,"causes":{"permission_denied":2,"locked":0,"other":1},"messages":["w: busy"]}],"errors":3,"causes":{"permission_denied":2,"locked":0,"other":1},"problem":null,"log_error":null,"result":null,"rescan":false,"elapsed_ms":50})json"},
          {"POST", "/api/v1/rules/reload", {}, 200, R"json({"revision":4})json"},
          {"POST",
           "/api/v1/rules/rule",
           {{"rule", "x"}, {"off", "1"}},
           404,
           R"json({"error":"not_found","message":"no such rule"})json"},
          {"GET",
           "/api/v1/rules/places",
           {},
           409,
           R"json({"error":"rules_pending","message":"Atlas Maior is still checking the rules; try again soon"})json"},
          {"GET",
           "/api/v1/rules/places",
           {{"id", "99"}},
           404,
           R"json({"error":"not_found","message":"no such item"})json"},
          {"GET",
           "/api/v1/rules",
           {{"id", "99"}, {"scan", "7"}},
           404,
           R"json({"error":"not_found","message":"no such item"})json"},
          {"GET",
           "/api/v1/rules",
           {{"id", "1"}, {"scan", "6"}},
           409,
           R"json({"error":"stale_scan","message":"the last scan is gone; reload","scan_id":7})json"},
          {"GET",
           "/api/v1/rules/groups",
           {{"id", "99"}},
           404,
           R"json({"error":"not_found","message":"no such item"})json"},
          {"GET",
           "/api/v1/nothing",
           {},
           404,
           R"json({"error":"not_found","message":"no such endpoint"})json"},
          {"GET",
           "/api/v1/rescan",
           {},
           405,
           R"json({"error":"method_not_allowed","message":"use POST"})json"},
      };
  for (const Golden& golden : cases) {
    const Response response = api.handle(Request{
        .method = std::string(golden.method),
        .path = std::string(golden.path),
        .params = golden.params,
        .host = std::format("127.0.0.1:{}", kPort),
        .token = std::string(kToken),
    });
    INFO(golden.method << " " << golden.path);
    CHECK(response.status == golden.status);
    CHECK(response.body == golden.body);
  }
}

TEST_CASE("a treemap with places before the first match has the stamp and no places") {
  GoldenBackend backend;
  const Api api(backend, AccessRules{.token = std::string(kToken), .port = kPort}, kAssets);
  const Response response = api.handle(Request{
      .method = "GET",
      .path = "/api/v1/treemap",
      .params = {{"id", "2"}, {"w", "100"}, {"h", "50"}, {"places", "1"}},
      .host = std::format("127.0.0.1:{}", kPort),
      .token = std::string(kToken),
  });
  CHECK(response.status == 200);
  CHECK(
      response.body ==
      R"json({"scan_id":7,"id":2,"w":100,"h":50,"truncated":false,"rects":[[2,-1,0,1,-1,0,0,100,50,1],[5,2,1,0,0,0,0,75,50,1],[6,2,1,0,0,75,0,25,50,1]],"labels":{},"values":{},"chains":{},"rules":{"state":"matching","revision":3},"places":{},"place_rules":[]})json");
}

}  // namespace
}  // namespace maior::api
