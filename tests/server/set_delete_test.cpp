#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <expected>
#include <filesystem>
#include <format>
#include <memory_resource>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "api/api.h"
#include "query/node.h"
#include "query/treemap.h"
#include "server/service.h"
#include "server/set_file.h"
#include "support/counting_memory.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/temp_dir.h"
#include "tree/builder.h"
#include "util/json_value.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using api::DeleteError;
using api::DeleteState;
using api::MemberState;
using Catch::Matchers::ContainsSubstring;
using removal::Answer;

// root/t/a/b/f1 5000, t/a/f2 300, t/c/f3 70, t/d/f4 40, keep/k 100; the set file is in the temp
// state directory, never in the real home.
struct Env {
  explicit Env(Answer answer = Answer::remove)
      : confirmation(std::make_shared<test::FakeConfirmation>(answer)) {
    test::write_file(root / "t/a/b/f1", 5000);
    test::write_file(root / "t/a/f2", 300);
    test::write_file(root / "t/c/f3", 70);
    test::write_file(root / "t/d/f4", 40);
    test::write_file(root / "keep/k", 100);
  }

  Service& start() {
    service.emplace(
        root.generic_string(), scans.scanner(), [](const std::string&) { return true; }, nullptr,
        DeleteOptions{.confirmation = confirmation,
                      .home = home,
                      .memory = memory,
                      .set_file = set_file,
                      .log_file = log_file,
                      .remote_confirmation = remote_confirmation});
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
    REQUIRE(service->ready());
    return *service;
  }

  Service& restart() {
    service.reset();
    return start();
  }

  void rescan() {
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
  }

  [[nodiscard]] std::string path(const std::string& relative) const {
    // Joined as text: generic_string() of libstdc++ joins "a//b" to "a/b", and the tests of other
    // spellings need the path as written.
    return root.generic_string() + "/" + relative;
  }

  [[nodiscard]] tree::NodeRef node(const std::string& relative) const {
    const auto found = query::resolve(*service->ready()->tree, path(relative));
    REQUIRE(found);
    return *found;
  }

  [[nodiscard]] std::uint64_t scan_id() const { return service->ready()->id; }

  api::SetEditDone add(const std::string& relative) {
    auto done = service->add_to_set(scan_id(), node(relative), service->status().set->revision);
    REQUIRE(done);
    return *done;
  }

  api::SetEditDone keep(const std::string& relative) {
    auto done = service->keep_in_set(scan_id(), node(relative), service->status().set->revision);
    REQUIRE(done);
    return *done;
  }

  [[nodiscard]] api::SetView view(bool check = false) const {
    auto shown = service->delete_set(check);
    REQUIRE(shown);
    return *shown;
  }

  [[nodiscard]] std::vector<std::string> members() const {
    std::vector<std::string> paths;
    // A local: MSVC does not yet keep a temporary of the range alive for the loop (C++23).
    const api::SetView shown = view();
    for (const api::SetMember& member : shown.members) paths.push_back(member.path);
    return paths;
  }

  void delete_set() {
    REQUIRE(service->start_set_delete(scan_id(), view().revision));
    service->wait_until_idle();
  }

  test::TempDir temp;
  fs::path root = fs::canonical(temp.path()) / "root";
  fs::path set_file = fs::canonical(temp.path()) / "state/maior/delete-set.json";
  fs::path log_file = fs::canonical(temp.path()) / "state/maior/deletes.log";
  test::HeldScans scans;
  std::shared_ptr<test::FakeConfirmation> confirmation;
  std::pmr::memory_resource* memory = std::pmr::get_default_resource();
  std::string home = "/nonexistent-home";
  bool remote_confirmation = false;
  std::optional<Service> service;
};

std::uint64_t own_allocated(const tree::Tree& tree, tree::NodeRef node) {
  std::uint64_t own = tree.allocated(node);
  for (const tree::NodeRef child : tree.children(node)) own -= tree.allocated(child);
  return own;
}

const api::MemberProgress member_of(const api::SetDeleteProgress& progress,
                                    const std::string& path) {
  const auto found = std::ranges::find(progress.members, path, &api::MemberProgress::path);
  if (found == progress.members.end()) FAIL("no member " << path);
  return *found;
}

TEST_CASE("drive review never acts as a general mark, even for an otherwise removable folder") {
  Env env(Answer::keep);
  auto& service = env.start();
  const auto id = env.scan_id();
  const auto revision = env.view().revision;
  for (const auto node : {tree::kRoot, env.node("t"), env.node("t/a"), env.node("t/a/f2")}) {
    CHECK_FALSE(service.can_review_owner(*service.ready(), node));
    const auto declined = service.mark_drive_folder(id, node, revision);
    REQUIRE_FALSE(declined);
    CHECK(declined.error().error == DeleteError::protected_item);
  }
  const auto stale_scan = service.mark_drive_folder(id + 1, env.node("t"), revision);
  REQUIRE_FALSE(stale_scan);
  CHECK(stale_scan.error().error == DeleteError::stale_scan);
  const auto stale_set = service.mark_drive_folder(id, env.node("t"), revision + 1);
  REQUIRE_FALSE(stale_set);
  CHECK(stale_set.error().error == DeleteError::stale_revision);
  CHECK(env.view().revision == revision);
  CHECK(env.view().members.empty());
  const auto item = env.node("t");
  env.scans.hold();
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  auto scanning = service.mark_drive_folder(id, item, revision);
  env.scans.let_go();
  service.wait_until_idle();
  REQUIRE_FALSE(scanning);
  CHECK(scanning.error().error == DeleteError::scan_running);
  CHECK(env.view().revision == revision);
  auto previous = service.mark_drive_folder(id, item, revision);
  REQUIRE_FALSE(previous);
  CHECK(previous.error().error == DeleteError::stale_scan);
  env.add("t");
  CHECK_FALSE(env.view().members.front().owner_reviewed);
  CHECK_FALSE(service.mark_drive_folder(env.scan_id(), env.node("t"), env.view().revision));
  CHECK(env.confirmation->asked_sets().empty());
  CHECK(env.confirmation->asked().empty());
  CHECK(fs::exists(env.root / "t/a/f2"));
}

TEST_CASE("a reviewed member cannot become an ordinary target after the native question") {
  const auto answer = GENERATE(Answer::keep, Answer::remove);
  Env env(answer);
  auto& service = env.start();
  const auto ready = service.ready();
  const auto node = env.node("keep");
  const auto identity = ready->tree->folder_identity(node);
  const auto parent = ready->tree->folder_identity(tree::kRoot);
  REQUIRE(identity);
  REQUIRE(parent);
  // The folder itself is a normal unprotected child of a temporary scan.
  // Even with the correct file ID a fabricated drive review cannot remove it.
  SetJobMember member{.node = node,
                      .item = {.root = env.root.generic_string(),
                               .names = {"keep"},
                               .dir = true,
                               .folder = identity,
                               .parents = {*parent}},
                      .files = 1,
                      .bytes = 100,
                      .drive_review = os::DriveReview{.identity = *identity,
                                                      .creation_ticks = 1,
                                                      .account_sid = "S-1-5-21-1-2-3-1000",
                                                      .owner_sid = "S-1-5-32-544"}};
  SetDeleteJob job(ready, {member}, {}, 0, env.home);
  const auto end = job.run(*env.confirmation, {});
  REQUIRE(env.confirmation->asked_sets().size() == 1);
  CHECK(env.confirmation->asked().empty());
  CHECK(fs::exists(env.root / "keep/k"));
  if (answer == Answer::keep) {
    CHECK(end == JobEnd::cancelled);
    CHECK(job.state() == DeleteState::cancelled);
  } else {
    CHECK(member_of(job.progress(), env.path("keep")).state == MemberState::skipped);
    CHECK(job.removed_paths().empty());
  }
}

TEST_CASE("a paused file mark never includes a replacement folder in a mixed review") {
  Env env(Answer::keep);
  env.remote_confirmation = GENERATE(false, true);
  env.start();
  env.add("t/c/f3");
  env.add("keep");
  const auto original = env.view();
  const auto scan = env.scan_id();
  fs::rename(env.root / "t/c/f3", env.temp.path() / "old");
  SECTION("the marked file disappears between scans") {
    env.rescan();
    const auto gone = env.view();
    REQUIRE(gone.present == 1);
    CHECK(gone.members.back().node == tree::kNoNode);
    CHECK(gone.members.back().paused_node == tree::kNoNode);
    env.restart();
  }
  SECTION("the new folder appears before the next scan") {}
  test::write_file(env.root / "t/c/f3/new", 50000);
  env.rescan();
  const auto check = [&] {
    for (bool disk : {false, true}) {
      const auto shown = env.view(disk);
      REQUIRE(shown.members.size() == 2);
      REQUIRE(shown.present == 1);
      CHECK(shown.allocated == env.service->ready()->tree->allocated(env.node("keep")));
      CHECK(shown.files == 1);
      const auto& paused = shown.members.back();
      CHECK(paused.node == tree::kNoNode);
      CHECK(paused.paused_node == env.node("t/c/f3"));
      REQUIRE(paused.changed);
      CHECK_THAT(*paused.changed, ContainsSubstring("folder replaced"));
      CHECK(paused.files == 0);
      CHECK(paused.allocated == 0);
    }
    const auto revision = env.view().revision;
    const auto refused = env.service->start_set_delete(env.scan_id(), revision);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().error == DeleteError::changed);
    CHECK(env.confirmation->asked_sets().empty());
    CHECK_FALSE(env.service->add_to_set(env.scan_id(), env.node("t/c"), revision));
    CHECK_FALSE(env.service->keep_in_set(env.scan_id(), env.node("t/c/f3/new"), revision));
    CHECK(env.view().revision == revision);
  };
  check();
  CHECK_FALSE(env.service->add_to_set(scan, env.node("t/c/f3"), env.view().revision));
  auto& again = env.restart();
  check();
  const auto revision = env.view().revision;
  CHECK_FALSE(again.add_to_set(env.scan_id(), env.node("t/c/f3"), original.revision));
  const auto renewed = env.add("t/c/f3");
  CHECK(renewed.result == api::SetResult::added);
  CHECK(renewed.revision == revision + 1);
  CHECK(env.view().present == 2);
  REQUIRE(again.undo_set(renewed.revision));
  check();
  env.add("t/c/f3");
  env.restart();
  CHECK(env.view().present == 2);
  CHECK(fs::file_size(env.root / "t/c/f3/new") == 50000);
  CHECK(fs::file_size(env.temp.path() / "old") == 70);
}

TEST_CASE("a paused folder keeps its exclusions until the owner unmarks it or the folder returns") {
  Env env(Answer::keep);
  env.start();
  env.add("t/a");
  env.keep("t/a/b");
  fs::rename(env.root / "t/a", env.temp.path() / "saved");
  test::write_file(env.root / "t/a", 50000);
  auto& service = env.restart();
  const auto paused = env.view(true);
  REQUIRE(paused.members.size() == 1);
  CHECK(paused.present == 0);
  CHECK(paused.members.front().paused_node == env.node("t/a"));
  CHECK(paused.kept == 1);
  CHECK_FALSE(service.start_set_delete(env.scan_id(), paused.revision));
  CHECK_FALSE(service.add_to_set(env.scan_id(), env.node("t/a"), paused.revision));
  REQUIRE(paused.members.front().kept.size() == 1);
  CHECK_FALSE(service.unkeep_in_set(paused.members.front().kept.front().entry, paused.revision));
  CHECK(env.view().revision == paused.revision);
  CHECK(env.confirmation->asked_sets().empty());
  env.add("keep");
  env.restart();
  CHECK(env.view().kept == 1);
  fs::rename(env.root / "t/a", env.temp.path() / "file");
  fs::rename(env.temp.path() / "saved", env.root / "t/a");
  env.rescan();
  const auto restored = env.view(true);
  CHECK(restored.present == 2);
  CHECK(restored.files == 2);
  CHECK(restored.kept == 1);
  const auto found = std::ranges::find(restored.members, env.path("t/a"), &api::SetMember::path);
  REQUIRE(found != restored.members.end());
  REQUIRE(found->kept.size() == 1);
  CHECK(found->kept.front().node == env.node("t/a/b"));
  CHECK_FALSE(found->changed);
}

TEST_CASE("a same-kind replacement stays marked and exclusions follow their own paths") {
  Env env(Answer::keep);
  env.start();
  env.add("t/a");
  env.keep("t/a/f2");
  env.add("keep/k");
  fs::rename(env.root / "t/a/f2", env.temp.path() / "excluded-file");
  test::write_file(env.root / "t/a/f2/new", 65536);
  fs::rename(env.root / "keep/k", env.temp.path() / "original");
  test::write_file(env.root / "keep/k", 131072);
  env.rescan();
  env.restart();
  const auto shown = env.view(true);
  CHECK(shown.present == 2);
  CHECK(shown.files == 2);
  CHECK(shown.kept == 1);
  for (const auto& member : shown.members) {
    CHECK(member.paused_node == tree::kNoNode);
    CHECK_FALSE(member.changed);
  }
  const auto kept = env.node("t/a/f2");
  const auto& tree = *env.service->ready()->tree;
  CHECK(shown.allocated == tree.allocated(env.node("t/a/b")) + tree.allocated(env.node("keep/k")));
  CHECK(tree.is_dir(kept));
}

TEST_CASE("legacy marks need a fresh selection unless an exclusion identifies a folder") {
  Env env(Answer::keep);
  REQUIRE(save_delete_set(env.set_file, env.root.generic_string(),
                          {{.path = env.path("t/c")},
                           {.path = env.path("t/d/f4")},
                           {.path = env.path("t/a"), .kept = {env.path("t/a/f2")}}}));
  auto& service = env.start();
  const auto shown = env.view();
  REQUIRE(shown.members.size() == 3);
  CHECK(shown.present == 1);
  CHECK(shown.kept == 1);
  CHECK(shown.members.front().path == env.path("t/a"));
  CHECK_FALSE(service.start_set_delete(env.scan_id(), shown.revision));
  env.add("t/c");
  env.restart();
  CHECK(env.view().present == 2);
  env.add("t/d/f4");
  env.restart();
  CHECK(env.view().present == 3);
  CHECK(env.view().kept == 1);
  CHECK(env.confirmation->asked_sets().empty());
}

TEST_CASE("a hard link can have just one visible name in the scan", "[posix]") {
  Env env;
  const auto file = env.root / "t/a/b/f1";
  const auto outside = env.root.parent_path() / "outside";
  fs::create_hard_link(file, outside);
  auto& service = env.start();
  env.add("t/a/b/f1");
  const auto shown = env.view(true);
  REQUIRE(shown.hard_links);
  CHECK(shown.allocated == test::allocated_bytes(file));
  CHECK(shown.files == 1);
  REQUIRE(shown.members.size() == 1);
  CHECK_FALSE(shown.members.front().changed);
  env.add("t/a");
  CHECK(env.view().hard_links);
  SECTION("excluding the folder with the link leaves only ordinary files") {
    env.keep("t/a/b");
    CHECK_FALSE(env.view(true).hard_links);
  }
  SECTION("deleting the marked folder preserves the outside name") {
    env.delete_set();
    REQUIRE(service.set_delete_progress().state == DeleteState::done);
    CHECK_FALSE(fs::exists(file));
    CHECK(fs::file_size(outside) == 5000);
    CHECK_FALSE(service.ready()->tree->has_hard_links(tree::kRoot));
  }
}

TEST_CASE("hard links affect only marks that include them after exclusions") {
  Env env;
  fs::create_hard_link(env.root / "t/a/b/f1", env.root / "first");
  auto& service = env.start();
  env.add("t/c");
  CHECK_FALSE(env.view().hard_links);
  env.add("t/a");
  CHECK(env.view().hard_links);
  env.keep("t/a/b/f1");
  const auto shown = env.view(true);
  CHECK_FALSE(shown.hard_links);
  for (const auto& member : shown.members) CHECK_FALSE(member.changed);
  const auto before = env.scan_id();
  env.delete_set();
  CHECK(service.set_delete_progress().state == DeleteState::done);
  CHECK(env.scan_id() == before + 1);
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK_FALSE(fs::exists(env.root / "t/a/f2"));
  env.add("first");
  REQUIRE(env.view().hard_links);
  env.delete_set();
  CHECK_FALSE(fs::exists(env.root / "first"));
  CHECK(service.ready()->tree->logical(env.node("t/a/b/f1")) == 5000);
}

TEST_CASE("both hard links in a set still match after the first removal") {
  Env env;
  fs::create_hard_link(env.root / "t/a/b/f1", env.root / "z");
  auto& service = env.start();
  env.add("t/a/b/f1");
  env.add("z");
  const auto shown = env.view(true);
  REQUIRE(shown.hard_links);
  CHECK(shown.allocated == test::allocated_bytes(env.root / "z"));
  CHECK(shown.files == 2);
  const auto before = env.scan_id();
  env.delete_set();
  CHECK(service.set_delete_progress().state == DeleteState::done);
  CHECK(env.scan_id() == before + 1);
  CHECK_FALSE(service.ready()->tree->has_hard_links(tree::kRoot));
  CHECK_FALSE(fs::exists(env.root / "t/a/b/f1"));
  CHECK_FALSE(fs::exists(env.root / "z"));
}

TEST_CASE("one hard link kept by an exclusion still needs a refresh") {
  Env env;
  const auto kept = env.root / "t/a/b/f1";
  fs::create_hard_link(kept, env.root / "t/a/alias");
  fs::create_hard_link(env.root / "t/c/f3", env.root / "t/c/twin");
  auto& service = env.start();
  const auto before = env.scan_id();
  REQUIRE(service.ready()->tree->logical(env.node("t/a/b/f1")) == 0);
  env.add("t");
  env.keep("t/a/b/f1");
  REQUIRE(env.view(true).hard_links);
  env.delete_set();
  REQUIRE(service.set_delete_progress().state == DeleteState::done);
  CHECK(env.scan_id() == before + 2);
  CHECK_FALSE(fs::exists(env.root / "t/a/alias"));
  CHECK_FALSE(fs::exists(env.root / "t/c"));
  CHECK(service.ready()->tree->logical(env.node("t/a/b/f1")) == 5000);
  CHECK(service.ready()->tree->allocated(env.node("t/a/b/f1")) == test::allocated_bytes(kept));
  const auto fresh = scan(env.root, {});
  REQUIRE(fresh);
  CHECK(service.ready()->stats.allocated == fresh->root().total.allocated);
  CHECK(service.ready()->stats.logical == fresh->root().total.logical);
  CHECK(service.ready()->stats.files == fresh->root().total.files);
}

TEST_CASE("a skipped hard link does not count as removed with its group") {
  Env env;
  const auto alias = env.root / "z";
  fs::create_hard_link(env.root / "t/a/b/f1", alias);
  auto& service = env.start();
  env.add("t/a/b/f1");
  env.add("z");
  env.confirmation->before_answer([&] { fs::rename(alias, env.root / "renamed"); });
  env.delete_set();
  const auto progress = service.set_delete_progress();
  REQUIRE(progress.state == DeleteState::done);
  CHECK(member_of(progress, env.path("z")).state == MemberState::skipped);
  CHECK_FALSE(fs::exists(env.root / "t/a/b/f1"));
  CHECK(service.ready()->tree->logical(env.node("renamed")) == 5000);
  CHECK_FALSE(env.view().hard_links);
}

TEST_CASE("a replaced hard-link exclusion keeps the whole marked folder") {
  Env env;
  const auto alias = env.root / "t/a/b/f1";
  fs::create_hard_link(alias, env.root / "first");
  test::set_modified_time(alias, 1'600'000'000);
  auto& service = env.start();
  env.add("t/a");
  env.keep("t/a/b/f1");
  fs::remove(alias);
  test::write_file(alias, 5000);
  fs::create_hard_link(alias, env.root / "replacement");
  test::set_modified_time(alias, 1'600'000'000);
  REQUIRE(env.view(true).members.front().changed);
  env.delete_set();
  CHECK(service.set_delete_progress().members.front().state == MemberState::skipped);
  CHECK(fs::exists(alias));
  CHECK(fs::exists(env.root / "t/a/f2"));
}

TEST_CASE("places are added by node, inside places are not, folders take members' places") {
  Env env;
  Service& service = env.start();
  CHECK(env.add("t/a/b").result == api::SetResult::added);
  CHECK(env.add("t/c").result == api::SetResult::added);
  CHECK(env.add("t/c").result == api::SetResult::present);
  CHECK(env.add("t/c/f3").result == api::SetResult::inside);
  CHECK(env.keep("t/a/b/f1").result == api::SetResult::kept);
  const api::SetEditDone t = env.add("t");
  CHECK(t.result == api::SetResult::added);
  CHECK(t.absorbed == 2);
  const api::SetView view = env.view();
  REQUIRE(view.members.size() == 1);
  CHECK(view.members[0].path == env.path("t"));
  REQUIRE(view.members[0].kept.size() == 1);
  CHECK(view.members[0].kept[0].path == env.path("t/a/b/f1"));
  CHECK(service.status().set->places == 1);
  CHECK(service.status().set->revision == view.revision);
}

TEST_CASE("a second tab cannot change marks or exclusions after another edit") {
  Env env;
  Service& service = env.start();
  env.add("t/a");
  env.keep("t/a/b");
  const auto shown = env.view();
  const auto next = env.add("t/c");
  const auto stale = [](const auto& result) {
    return !result && result.error().error == DeleteError::stale_revision;
  };
  CHECK(stale(service.add_to_set(env.scan_id(), env.node("t/d"), shown.revision)));
  CHECK(stale(service.keep_in_set(env.scan_id(), env.node("t/a/f2"), shown.revision)));
  CHECK(stale(service.unkeep_in_set(shown.members[0].kept[0].entry, shown.revision)));
  CHECK(stale(service.remove_from_set(std::array{shown.members[0].entry}, shown.revision)));
  CHECK(stale(service.clear_set(shown.revision)));
  CHECK(stale(service.undo_set(shown.revision)));
  CHECK(env.view().revision == next.revision);
  CHECK(env.view().members.size() == 2);
  CHECK(env.view().kept == 1);
  REQUIRE(service.undo_set(next.revision));
  CHECK(env.members() == std::vector<std::string>{env.path("t/a")});
  CHECK(env.view().kept == 1);
}

TEST_CASE("sizes of the set leave out the kept items") {
  Env env(Answer::keep);
  Service& service = env.start();
  const tree::Tree& tree = *service.ready()->tree;
  env.add("t");
  env.add("keep/k");
  env.keep("t/c");
  const api::SetView view = env.view();
  REQUIRE(view.members.size() == 2);
  const api::SetMember& t = view.members[0];
  CHECK(t.path == env.path("t"));
  CHECK(t.node == env.node("t"));
  CHECK(t.dir);
  CHECK(t.kept_allocated == tree.allocated(env.node("t/c")));
  CHECK(t.allocated == tree.allocated(env.node("t")) - tree.allocated(env.node("t/c")) -
                           own_allocated(tree, env.node("t")));
  CHECK(t.files == 3);
  CHECK(view.present == 2);
  CHECK(view.kept == 1);
  CHECK(view.files == 4);
  CHECK(view.allocated == t.allocated + tree.allocated(env.node("keep/k")));
  CHECK(view.scan_id == env.scan_id());

  const api::Api api(service, {.token = "test", .port = 4321}, {});
  const auto response = api.handle(
      {.method = "GET",
       .path = "/api/v1/treemap",
       .params = {{"id", "0"}, {"w", "400"}, {"h", "300"}, {"set", "1"}, {"label_w", "0"}},
       .host = "127.0.0.1:4321",
       .token = "test"});
  REQUIRE(response.status == 200);
  const auto map = test::json(response);
  CHECK(map.find("scan_id")->number()->count == view.scan_id);
  CHECK(map.find("set")->find("revision")->number()->count == view.revision);
  CHECK(map.find("values")->find("0")->number()->count == view.allocated);

  env.delete_set();
  REQUIRE(service.set_delete_progress().state == DeleteState::cancelled);
  const auto asked = env.confirmation->asked_sets();
  REQUIRE(asked.size() == 1);
  CHECK(asked.front().allocated == view.allocated);
  CHECK(asked.front().files == view.files);
  CHECK(asked.front().kept == view.kept);
}

TEST_CASE("protected places, changed places and stale scans are refused") {
  Env env;
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  const auto root = service.add_to_set(id, tree::kRoot, service.status().set->revision);
  REQUIRE_FALSE(root);
  CHECK(root.error().error == DeleteError::protected_item);
  const auto stale = service.add_to_set(id + 1, env.node("t"), service.status().set->revision);
  REQUIRE_FALSE(stale);
  CHECK(stale.error().error == DeleteError::stale_scan);
  CHECK(stale.error().scan_id == id);
  const auto missing =
      service.add_to_set(id, tree::NodeRef(100000), service.status().set->revision);
  REQUIRE_FALSE(missing);
  CHECK(missing.error().error == DeleteError::not_found);

  test::write_file(env.root / "t/c/f3", 71);
  const auto changed = service.add_to_set(id, env.node("t/c/f3"), service.status().set->revision);
  REQUIRE_FALSE(changed);
  CHECK(changed.error().error == DeleteError::changed);

  fs::rename(env.root / "t/a", env.root / "t/a-moved");
  fs::create_directory_symlink(env.root / "t/a-moved", env.root / "t/a");
  const auto link = service.add_to_set(id, env.node("t/a/b"), service.status().set->revision);
  REQUIRE_FALSE(link);
  CHECK(link.error().error == DeleteError::changed);

  const auto outside = service.keep_in_set(id, env.node("t/d"), service.status().set->revision);
  REQUIRE_FALSE(outside);
  CHECK(outside.error().error == DeleteError::not_in_set);
  CHECK(env.view().members.empty());
}

TEST_CASE("remove, unkeep and clear by entry") {
  Env env;
  Service& service = env.start();
  env.add("t");
  env.add("keep");
  env.keep("t/c");
  api::SetView view = env.view();
  const std::uint64_t kept = view.members[0].kept[0].entry;
  REQUIRE(service.unkeep_in_set(kept, service.status().set->revision));
  CHECK_FALSE(service.unkeep_in_set(kept, service.status().set->revision));
  view = env.view();
  CHECK(view.members[0].kept.empty());
  const auto removed =
      service.remove_from_set(std::array{view.members[1].entry}, service.status().set->revision);
  REQUIRE(removed);
  CHECK(removed->removed == 1);
  CHECK(removed->revision > view.revision);
  const auto again =
      service.remove_from_set(std::array{view.members[1].entry}, service.status().set->revision);
  REQUIRE_FALSE(again);
  CHECK(again.error().error == DeleteError::not_found);
  REQUIRE(service.clear_set(service.status().set->revision));
  CHECK(env.view().members.empty());
  CHECK(service.status().set->places == 0);
}

TEST_CASE("a confirmed set delete removes the members, leaves the kept item, updates the tree") {
  Env env;
  Service& service = env.start();
  const auto before = service.ready();
  const tree::Tree& old = *before->tree;
  env.add("t");
  env.add("keep/k");
  env.keep("t/a/b/f1");
  const std::uint64_t kept_bytes = old.allocated(env.node("t/a/b/f1"));
  // The folders above the kept file stay, with their own blocks (none on tmpfs and APFS).
  std::uint64_t folders_left = 0;
  for (const char* folder : {"t", "t/a", "t/a/b"})
    folders_left += own_allocated(old, env.node(folder));
  const std::uint64_t t_bytes = old.allocated(env.node("t")) - kept_bytes - folders_left;
  const std::uint64_t k_bytes = old.allocated(env.node("keep/k"));

  env.delete_set();

  const auto asked = env.confirmation->asked_sets();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].places == 2);
  CHECK(asked[0].kept == 1);
  CHECK(asked[0].files == 4);
  CHECK(asked[0].allocated == t_bytes + k_bytes);
  REQUIRE(asked[0].largest.size() == 2);
  CHECK(asked[0].largest[0].path == env.path("t"));
  CHECK(asked[0].largest[0].allocated == t_bytes);
  REQUIRE(asked[0].folders.size() == 2);
  CHECK(asked[0].folders[0].path == env.root.generic_string());
  CHECK(asked[0].folders[0].places == 1);
  CHECK(asked[0].folders[1].path == env.path("keep"));

  const api::SetDeleteProgress progress = service.set_delete_progress();
  CHECK(progress.state == DeleteState::done);
  CHECK(progress.errors == 0);
  CHECK(member_of(progress, env.path("t")).state == MemberState::removed);
  CHECK(member_of(progress, env.path("t")).removed_files == 3);
  CHECK(member_of(progress, env.path("keep/k")).state == MemberState::removed);
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK_FALSE(fs::exists(env.root / "t/a/f2"));
  CHECK_FALSE(fs::exists(env.root / "t/c"));
  CHECK_FALSE(fs::exists(env.root / "keep/k"));
  CHECK(fs::exists(env.root / "keep"));

  const auto after = service.ready();
  REQUIRE(progress.new_scan_id);
  CHECK(*progress.new_scan_id == after->id);
  CHECK(after->id != before->id);
  const tree::Tree& tree = *after->tree;
  const auto t = query::resolve(tree, env.path("t"));
  REQUIRE(t);
  CHECK(tree.files(*t) == 1);
  CHECK(tree.dirs(*t) == 2);
  CHECK(query::resolve(tree, env.path("t/a/b/f1")));
  CHECK_FALSE(query::resolve(tree, env.path("t/c")));
  CHECK_FALSE(query::resolve(tree, env.path("keep/k")));
  CHECK(tree.files(tree::kRoot) == 1);
  CHECK(tree.allocated(tree::kRoot) == old.allocated(tree::kRoot) - asked[0].allocated);
  CHECK(after->stats.files == 1);
  CHECK(env.view().members.empty());
  CHECK(load_delete_set(env.set_file, env.root.generic_string()).value().members.empty());
  CHECK(service.status().set_delete_state == DeleteState::done);
}

TEST_CASE("cancel and time-out of the set dialog leave everything in place") {
  Env env(Answer::keep);
  Service& service = env.start();
  env.add("t");
  const std::uint64_t id = env.scan_id();
  env.delete_set();
  CHECK(service.set_delete_progress().state == DeleteState::cancelled);
  CHECK_FALSE(service.set_delete_progress().log_error);
  CHECK_FALSE(fs::exists(env.log_file));
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK(env.scan_id() == id);
  CHECK(env.members() == std::vector<std::string>{env.path("t")});
}

TEST_CASE("a changed mark or exclusion refuses the reviewed set before any dialog") {
  Env env(Answer::keep);
  Service& service = env.start();
  env.add("t/a");
  const auto shown = env.view(true);
  SECTION("another tab adds a mark") { env.add("t/c"); }
  SECTION("another tab keeps a file") { env.keep("t/a/f2"); }
  SECTION("another process edits this root") {
    SetStore other(env.set_file, env.root.generic_string());
    auto access = other.lock();
    REQUIRE(access.set().keep(env.path("t/a/f2")));
    REQUIRE(access.commit());
  }
  const auto result = service.start_set_delete(shown.scan_id, shown.revision);
  REQUIRE_FALSE(result);
  CHECK(result.error().error == DeleteError::stale_revision);
  CHECK(service.set_delete_progress().state == DeleteState::idle);
  CHECK(env.confirmation->asked_sets().empty());
  CHECK(fs::exists(env.root / "t/a/f2"));
  const auto fresh = env.view(true);
  REQUIRE(service.start_set_delete(fresh.scan_id, fresh.revision));
  service.wait_until_idle();
  REQUIRE(env.confirmation->asked_sets().size() == 1);
  CHECK(env.confirmation->asked_sets()[0].places == fresh.present);
  CHECK(env.confirmation->asked_sets()[0].kept == fresh.kept);
  CHECK(env.view().revision == fresh.revision);
}

TEST_CASE("the dialog freezes one root across servers and cancellation releases it") {
  Env env(Answer::keep);
  Service& first = env.start();
  env.add("t/a");
  env.keep("t/a/b");
  auto second_dialog = std::make_shared<test::FakeConfirmation>(Answer::keep);
  Service second(
      env.root.generic_string(), disk_scanner(1), nullptr, nullptr,
      DeleteOptions{.confirmation = second_dialog, .home = env.home, .set_file = env.set_file});
  REQUIRE(second.start_rescan() == api::RescanStart::started);
  second.wait_until_idle();
  const auto before = second.delete_set(false).value();
  env.confirmation->hold();
  const auto shown = env.view();
  REQUIRE(first.start_set_delete(shown.scan_id, shown.revision));
  env.confirmation->wait_asked(1);
  const auto busy = [](const auto& result) {
    return !result && result.error().error == DeleteError::delete_running;
  };
  CHECK(busy(second.clear_set(before.revision)));
  CHECK(busy(second.unkeep_in_set(before.members[0].kept[0].entry, before.revision)));
  CHECK(busy(second.start_set_delete(before.scan_id, before.revision)));
  CHECK(busy(second.start_delete(before.scan_id, before.members[0].node)));
  CHECK(second_dialog->asked_sets().empty());
  CHECK(second_dialog->asked().empty());
  CHECK(second.delete_set(false)->revision == before.revision);
  CHECK(save_delete_set(env.set_file, "/s", {{.path = "/s/other"}}));
  env.confirmation->let_go();
  first.wait_until_idle();
  CHECK(first.set_delete_progress().state == DeleteState::cancelled);
  CHECK(fs::exists(env.root / "t/a/f2"));
  REQUIRE(second.clear_set(before.revision));
  CHECK(first.delete_set(false)->members.empty());
  CHECK(load_delete_set(env.set_file, "/s").value().members.size() == 1);
}

TEST_CASE("a stop of the server during the set dialog removes nothing") {
  Env env;
  env.start();
  env.add("t");
  env.confirmation->hold();
  REQUIRE(env.service->start_set_delete(env.scan_id(), env.view().revision));
  env.confirmation->wait_asked(1);
  env.service.reset();
  CHECK(fs::exists(env.root / "t/a/b/f1"));
}

TEST_CASE("while a set delete runs: no set change, no other delete, no rescan") {
  Env env;
  Service& service = env.start();
  env.add("t/a");
  env.confirmation->hold();
  const std::uint64_t id = env.scan_id();
  const tree::NodeRef c = env.node("t/c");
  const std::uint64_t entry = env.view().members[0].entry;
  REQUIRE(service.start_set_delete(id, service.status().set->revision, 234));
  env.confirmation->wait_asked(1);
  CHECK(service.set_delete_progress().state == DeleteState::confirming);
  CHECK(service.set_delete_progress().attempt == 234);
  CHECK(service.delete_progress().busy);

  const auto busy = [](const auto& result) {
    return !result && result.error().error == DeleteError::delete_running;
  };
  CHECK(busy(service.add_to_set(id, c, service.status().set->revision)));
  CHECK(busy(service.keep_in_set(id, c, service.status().set->revision)));
  CHECK(busy(service.remove_from_set(std::array{entry}, service.status().set->revision)));
  CHECK(busy(service.undo_set(service.status().set->revision)));
  CHECK(busy(service.unkeep_in_set(entry, service.status().set->revision)));
  CHECK(busy(service.clear_set(service.status().set->revision)));
  CHECK(busy(service.start_set_delete(id, service.status().set->revision, 235)));
  CHECK(busy(service.start_delete(id, c)));
  CHECK(service.start_rescan() == api::RescanStart::delete_running);
  CHECK(service.delete_set(false));

  env.confirmation->let_go();
  service.wait_until_idle();
  CHECK(service.set_delete_progress().state == DeleteState::done);
  CHECK(service.set_delete_progress().attempt == 234);
  CHECK_FALSE(service.set_delete_progress().busy);
  CHECK(fs::exists(env.root / "t/c/f3"));
}

TEST_CASE("no set delete while a scan runs, of a stale scan, or of an empty set") {
  Env env;
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  const auto empty = service.start_set_delete(id, service.status().set->revision);
  REQUIRE_FALSE(empty);
  CHECK(empty.error().error == DeleteError::set_empty);
  env.add("t");
  const auto stale = service.start_set_delete(id + 1, service.status().set->revision);
  REQUIRE_FALSE(stale);
  CHECK(stale.error().error == DeleteError::stale_scan);
  env.scans.hold();
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  const auto scanning = service.start_set_delete(id, service.status().set->revision);
  REQUIRE_FALSE(scanning);
  CHECK(scanning.error().error == DeleteError::scan_running);
  env.scans.let_go();
  service.wait_until_idle();
  CHECK(env.confirmation->asked_sets().empty());
}

TEST_CASE("the set survives a restart") {
  Env env;
  env.start();
  env.add("t");
  env.add("keep/k");
  env.keep("t/c");
  const std::uint64_t revision = env.view().revision;
  Service& again = env.restart();
  const api::SetView view = env.view();
  CHECK(view.revision != revision);
  REQUIRE(view.members.size() == 2);
  CHECK(view.members[0].path == env.path("t"));
  CHECK(view.members[0].node == env.node("t"));
  REQUIRE(view.members[0].kept.size() == 1);
  CHECK(view.members[0].kept[0].path == env.path("t/c"));
  CHECK(again.status().set->places == 2);
}

TEST_CASE("a rescan keeps the set and marks a gone place; the delete skips it") {
  Env env;
  Service& service = env.start();
  env.add("t/c");
  env.add("t/d");
  fs::remove_all(env.root / "t/c");
  env.rescan();
  api::SetView view = env.view();
  REQUIRE(view.members.size() == 2);
  CHECK(view.members[0].path == env.path("t/d"));
  CHECK(view.members[1].path == env.path("t/c"));
  CHECK(view.members[1].node == tree::kNoNode);
  CHECK(view.present == 1);

  env.delete_set();
  const auto asked = env.confirmation->asked_sets();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].places == 1);
  CHECK_FALSE(fs::exists(env.root / "t/d"));
  view = env.view();
  REQUIRE(view.members.size() == 1);
  CHECK(view.members[0].path == env.path("t/c"));
  const auto only_gone = service.start_set_delete(env.scan_id(), service.status().set->revision);
  REQUIRE_FALSE(only_gone);
  CHECK(only_gone.error().error == DeleteError::set_empty);
}

TEST_CASE("a member that changed is skipped and stays in the set; the others go") {
  Env env;
  const bool unwritable = GENERATE(false, true);
  CAPTURE(unwritable);
  if (unwritable) {
    env.log_file = fs::canonical(env.temp.path()) / "blocked/deletes.log";
    test::write_text(env.log_file.parent_path(), "ordinary file");
  }
  Service& service = env.start();
  env.add("t/a");
  env.add("t/c/f3");
  test::write_file(env.root / "t/c/f3", 71);
  CHECK(env.view(true).members[1].changed);
  CHECK_FALSE(env.view(true).members[0].changed);
  env.delete_set();
  const api::SetDeleteProgress progress = service.set_delete_progress();
  CHECK(progress.state == DeleteState::done);
  CHECK(progress.log_error.has_value() == unwritable);
  CHECK(env.confirmation->asked_sets().size() == 1);
  CHECK(member_of(progress, env.path("t/a")).state == MemberState::removed);
  const api::MemberProgress skipped = member_of(progress, env.path("t/c/f3"));
  CHECK(skipped.state == MemberState::skipped);
  REQUIRE(skipped.reason);
  CHECK_THAT(*skipped.reason, ContainsSubstring("changed since the scan"));
  CHECK_FALSE(fs::exists(env.root / "t/a"));
  CHECK(fs::exists(env.root / "t/c/f3"));
  CHECK(env.members() == std::vector<std::string>{env.path("t/c/f3")});
  CHECK(env.view().members[0].node != tree::kNoNode);
}

TEST_CASE("a set delete adds one line per place to the delete log, with the set size") {
  Env env;
  Service& service = env.start();
  env.add("t/a");
  env.add("t/c/f3");
  const std::uint64_t a_bytes = service.ready()->tree->allocated(env.node("t/a"));
  test::write_file(env.root / "t/c/f3", 71);
  env.delete_set();
  CHECK_FALSE(service.set_delete_progress().log_error);
  const std::string text = test::read_text(env.log_file);
  std::vector<JsonValue> lines;
  for (std::size_t at = 0; at < text.size(); at = text.find('\n', at) + 1) {
    auto line = parse_json(std::string_view(text).substr(at, text.find('\n', at) - at));
    REQUIRE(line);
    lines.push_back(std::move(*line));
  }
  REQUIRE(lines.size() == 2);
  CHECK(*lines[0].find("path")->string() == env.path("t/a"));
  CHECK(*lines[0].find("result")->string() == "done");
  CHECK(lines[0].find("bytes")->number()->count == a_bytes);
  CHECK(lines[0].find("files")->number()->count == 2);
  CHECK(lines[0].find("set_places")->number()->count == 2);
  CHECK(*lines[1].find("path")->string() == env.path("t/c/f3"));
  CHECK_THAT(*lines[1].find("result")->string(),
             ContainsSubstring("skipped: ") && ContainsSubstring("changed since the scan"));
  CHECK(lines[1].find("files")->number()->count == 0);
  CHECK(lines[1].find("set_places")->number()->count == 2);
}

TEST_CASE("a link swapped in on the way: the member is skipped, both copies stay") {
  Env env;
  Service& service = env.start();
  env.add("t/a/b");
  env.add("t/d");
  fs::rename(env.root / "t/a", env.root / "t/a-moved");
  fs::create_directory_symlink(env.root / "t/a-moved", env.root / "t/a");
  env.delete_set();
  const api::SetDeleteProgress progress = service.set_delete_progress();
  CHECK(member_of(progress, env.path("t/a/b")).state == MemberState::skipped);
  CHECK(member_of(progress, env.path("t/d")).state == MemberState::removed);
  CHECK(fs::exists(env.root / "t/a-moved/b/f1"));
  CHECK(fs::is_symlink(env.root / "t/a"));
}

TEST_CASE("a member swapped during the dialog is checked again before its removal") {
  Env env;
  Service& service = env.start();
  env.add("t/c");
  env.confirmation->before_answer([&] {
    fs::rename(env.root / "t/c", env.root / "t/c-old");
    test::write_file(env.root / "t/c", 10);
  });
  env.delete_set();
  CHECK(member_of(service.set_delete_progress(), env.path("t/c")).state == MemberState::skipped);
  CHECK(fs::exists(env.root / "t/c"));
  CHECK(fs::exists(env.root / "t/c-old/f3"));
}

// [posix]: a folder locked by its mode makes the errors.
TEST_CASE("errors inside a member: it is reported, stays in the set, and a rescan follows",
          "[posix]") {
  Env env;
  test::write_file(env.root / "t/locked/x", 10);
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  env.add("t");
  env.add("keep/k");
  fs::permissions(env.root / "t/locked", fs::perms::none);
  env.delete_set();
  fs::permissions(env.root / "t/locked", fs::perms::owner_all);
  const api::SetDeleteProgress progress = service.set_delete_progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK(progress.rescan);
  CHECK(progress.errors == 1);
  CHECK(progress.denied == 1);
  const api::MemberProgress t = member_of(progress, env.path("t"));
  CHECK(t.state == MemberState::failed);
  CHECK(t.denied == 1);
  CHECK(t.locked == 0);
  REQUIRE(t.messages.size() == 1);
  CHECK_THAT(t.messages[0], ContainsSubstring("locked"));
  CHECK(member_of(progress, env.path("keep/k")).state == MemberState::removed);
  CHECK(env.members() == std::vector<std::string>{env.path("t")});
  CHECK(env.scan_id() > id);
  CHECK(query::resolve(*service.ready()->tree, env.path("t/locked")));
}

TEST_CASE("a failure after the removal of a set ends the job as failed and rescans") {
  Env env;
  test::FailingMemory failing;
  env.memory = &failing;
  env.start();
  env.add("t/a");
  env.keep("t/a/b");
  const std::uint64_t id = env.scan_id();
  env.delete_set();
  const api::SetDeleteProgress progress = env.service->set_delete_progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK(progress.rescan);
  REQUIRE(progress.problem);
  CHECK_THAT(*progress.problem, ContainsSubstring("after the removal"));
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK_FALSE(fs::exists(env.root / "t/a/f2"));
  CHECK(env.scan_id() > id);
  CHECK(env.members().empty());
}

TEST_CASE("a failure before the removal of a set removes nothing") {
  Env env;
  env.confirmation->before_answer([] { throw std::runtime_error("no dialog"); });
  env.start();
  env.add("t/a");
  env.delete_set();
  const api::SetDeleteProgress progress = env.service->set_delete_progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK_FALSE(progress.rescan);
  REQUIRE(progress.problem);
  CHECK_THAT(*progress.problem, ContainsSubstring("no dialog"));
  CHECK(fs::exists(env.root / "t/a/f2"));
  CHECK(env.members().size() == 1);
}

// Kept items renamed, replaced or spelled in another way after the choice: the member that holds
// them is skipped whole, nothing of it goes.
TEST_CASE("a kept item renamed after the scan: its member is skipped whole") {
  Env env;
  env.start();
  env.add("t/a");
  env.keep("t/a/b");
  fs::rename(env.root / "t/a/b", env.root / "t/a/B2");
  env.delete_set();
  const api::SetDeleteProgress progress = env.service->set_delete_progress();
  const api::MemberProgress member = member_of(progress, env.path("t/a"));
  CHECK(member.state == MemberState::skipped);
  REQUIRE(member.reason);
  CHECK_THAT(*member.reason, ContainsSubstring("excluded item"));
  CHECK(fs::exists(env.root / "t/a/B2/f1"));
  CHECK(fs::exists(env.root / "t/a/f2"));
  CHECK(env.members() == std::vector<std::string>{env.path("t/a")});
}

TEST_CASE("the review and the final check reject a different folder with the same name") {
  Env env;
  env.start();
  env.add("t/a");
  fs::rename(env.root / "t/a", env.root / "t/old");
  test::write_file(env.root / "t/a/other", 100);
  const auto review = env.view(true);
  REQUIRE(review.members.size() == 1);
  CHECK(review.members.front().changed.has_value());
  env.delete_set();
  const auto progress = env.service->set_delete_progress();
  CHECK(member_of(progress, env.path("t/a")).state == MemberState::skipped);
  CHECK(fs::exists(env.root / "t/old/f2"));
  CHECK(fs::exists(env.root / "t/a/other"));
}

TEST_CASE("a different directory with the excluded name protects the whole marked folder") {
  Env env;
  env.start();
  env.add("t/a");
  env.keep("t/a/b");
  fs::rename(env.root / "t/a/b", env.root / "t/a/old");
  test::write_file(env.root / "t/a/b/new", 100);
  const auto review = env.service->delete_set(true);
  REQUIRE(review);
  REQUIRE(review->members.size() == 1);
  CHECK(review->members.front().changed.has_value());
  env.delete_set();
  const auto progress = env.service->set_delete_progress();
  CHECK(member_of(progress, env.path("t/a")).state == MemberState::skipped);
  CHECK(fs::exists(env.root / "t/a/old/f1"));
  CHECK(fs::exists(env.root / "t/a/b/new"));
  CHECK(fs::exists(env.root / "t/a/f2"));
}

TEST_CASE("a kept item renamed only in case: its member is skipped whole") {
  Env env;
  env.start();
  env.add("t/a");
  env.keep("t/a/b");
  fs::rename(env.root / "t/a/b", env.root / "t/a/B");
  env.delete_set();
  const api::SetDeleteProgress progress = env.service->set_delete_progress();
  const api::MemberProgress member = member_of(progress, env.path("t/a"));
  CHECK(member.state == MemberState::skipped);
  CHECK(fs::exists(env.root / "t/a/B/f1"));
  CHECK(fs::exists(env.root / "t/a/f2"));
}

TEST_CASE("a kept item replaced after the scan: its member is skipped whole") {
  Env env;
  env.start();
  env.add("t/a");
  env.keep("t/a/b");
  env.keep("t/a/f2");
  fs::remove(env.root / "t/a/f2");
  test::write_file(env.root / "t/a/f2", 301);
  env.delete_set();
  const api::SetDeleteProgress progress = env.service->set_delete_progress();
  const api::MemberProgress member = member_of(progress, env.path("t/a"));
  CHECK(member.state == MemberState::skipped);
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK(fs::exists(env.root / "t/a/f2"));

  fs::remove_all(env.root / "t/a/b");
  test::write_file(env.root / "t/a/b", 10);
  fs::remove(env.root / "t/a/f2");
  test::write_file(env.root / "t/a/f2", 300);
  env.delete_set();
  CHECK(member_of(env.service->set_delete_progress(), env.path("t/a")).state ==
        MemberState::skipped);
  CHECK(fs::exists(env.root / "t/a/b"));
}

TEST_CASE("the check of the review finds a kept item that was renamed on disk") {
  Env env;
  env.start();
  env.add("t/a");
  env.add("t/c");
  env.keep("t/a/b/f1");
  env.keep("t/a/f2");
  fs::rename(env.root / "t/a/b/f1", env.root / "t/a/b/f1-renamed");
  const auto find = [&](const api::SetView& view, const std::string& relative) {
    const auto found = std::ranges::find(view.members, env.path(relative), &api::SetMember::path);
    if (found == view.members.end()) FAIL("no member " << relative);
    return *found;
  };
  const api::SetMember quick = find(env.view(), "t/a");
  CHECK_FALSE(quick.changed);
  REQUIRE(quick.kept.size() == 2);
  CHECK_FALSE(quick.kept[0].changed);

  const api::SetView shown = env.view(true);
  const api::SetMember a = find(shown, "t/a");
  REQUIRE(a.changed);
  CHECK_THAT(*a.changed, ContainsSubstring("the excluded item b/f1 is gone or renamed"));
  REQUIRE(a.kept.size() == 2);
  REQUIRE(a.kept[0].path == env.path("t/a/b/f1"));
  REQUIRE(a.kept[0].changed);
  CHECK_THAT(*a.kept[0].changed, ContainsSubstring("gone or renamed"));
  CHECK_FALSE(a.kept[1].changed);
  CHECK_FALSE(find(shown, "t/c").changed);

  env.delete_set();
  const api::MemberProgress skipped =
      member_of(env.service->set_delete_progress(), env.path("t/a"));
  CHECK(skipped.state == MemberState::skipped);
  CHECK_THAT(*skipped.reason, ContainsSubstring("the excluded item b/f1 is gone or renamed"));
  CHECK(fs::exists(env.root / "t/a/f2"));
}

TEST_CASE("a kept path that the delete cannot hold by its names is named, a sound one is not") {
  Env env;
  env.start();
  const tree::Tree& tree = *env.service->ready()->tree;
  const tree::NodeRef a = env.node("t/a");
  const std::string member = env.path("t/a");
  CHECK_FALSE(unsure_kept(tree, a, member, env.path("t/a/b")));
  CHECK_FALSE(unsure_kept(tree, a, member, env.path("t/a/gone")));
  CHECK(unsure_kept(tree, a, member, env.path("t/a//b")) ==
        "the excluded item is not a plain path inside its marked item");
  CHECK(unsure_kept(tree, a, member, env.path("t/c/f3")) ==
        "the excluded item is not a plain path inside its marked item");
  CHECK(unsure_kept(tree, a, member, member).has_value());

  tree::TreeBuilder builder("/r/.", 0);
  const tree::NodeRef made = builder.add_dir(tree::kRoot, "a", 0, {});
  builder.add_file(made, "k", 10, 10, {});
  const tree::Tree odd = std::move(builder).build();
  const auto odd_a = query::resolve(odd, "/r/a");
  REQUIRE(odd_a);
  CHECK(unsure_kept(odd, *odd_a, "/r/a", "/r/a/k") ==
        "the excluded item has another path in the last scan");
}

TEST_CASE("a member the delete cannot hold is reported as skipped, out of the question") {
  Env env;
  env.start();
  const std::shared_ptr<const api::ReadyScan> scan = env.service->ready();
  const tree::Tree& tree = *scan->tree;
  const auto member = [&](const std::string& relative, std::vector<std::string> names) {
    const tree::NodeRef node = env.node(relative);
    return SetJobMember{
        .node = node,
        .item = removal::TreeItem{.root = env.root.generic_string(),
                                  .names = std::move(names),
                                  .dir = true,
                                  .modified = tree.modified(node),
                                  .folder = tree.folder_identity(node),
                                  .parents = {tree.folder_identity(tree::kRoot).value(),
                                              tree.folder_identity(env.node("t")).value()}},
        .files = tree.files(node),
        .bytes = tree.allocated(node)};
  };
  SetJobMember unsure = member("t/a", {"t", "a"});
  unsure.skip =
      "the excluded item has another path in the last scan; nothing of this item was removed";
  std::vector<SetJobMember> members;
  members.push_back(std::move(unsure));
  members.push_back(member("t/c", {"t", "c"}));
  SetDeleteJob job(scan, std::move(members), {}, 0, env.home);
  CHECK(job.question().places == 1);
  CHECK(job.question().allocated == tree.allocated(env.node("t/c")));
  REQUIRE(job.question().largest.size() == 1);
  CHECK(job.question().largest[0].path == env.path("t/c"));

  test::FakeConfirmation yes(Answer::remove);
  CHECK(job.run(yes, {}) == JobEnd::removed);
  const api::SetDeleteProgress progress = job.progress();
  CHECK(progress.total_bytes == tree.allocated(env.node("t/c")));
  const api::MemberProgress skipped = member_of(progress, env.path("t/a"));
  CHECK(skipped.state == MemberState::skipped);
  CHECK(skipped.reason ==
        "the excluded item has another path in the last scan; nothing of this "
        "item was removed");
  CHECK(member_of(progress, env.path("t/c")).state == MemberState::removed);
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK_FALSE(fs::exists(env.root / "t/c"));
  const std::vector<DeleteLogLine> lines = job.take_log_lines("");
  REQUIRE(lines.size() == 2);
  CHECK(lines[1].path == env.path("t/a"));
  CHECK(lines[1].result.starts_with("skipped: the excluded item has another path"));
}

TEST_CASE("kept items that are all in place: the member goes, they stay") {
  Env env;
  env.start();
  env.add("t/a");
  env.keep("t/a/b/f1");
  env.delete_set();
  CHECK(member_of(env.service->set_delete_progress(), env.path("t/a")).state ==
        MemberState::removed);
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK_FALSE(fs::exists(env.root / "t/a/f2"));
}

TEST_CASE("a set file with other spellings of paths: those members are dropped with a warning") {
  Env env;
  const std::string a = env.path("t/a");
  const std::string c = env.path("t/c");
  const std::string d = env.path("t/d");
  REQUIRE(save_delete_set(
      env.set_file, env.root.generic_string(),
      {SavedMember{.path = a, .kept = {a + "//b"}}, SavedMember{.path = c, .kept = {c + "/./f3"}},
       SavedMember{.path = d, .kept = {d + "/../a"}}, SavedMember{.path = env.path("keep//k")},
       SavedMember{.path = env.root.generic_string() + "/t/a/../keep"}}));
  env.start();
  const api::SetView shown = env.view();
  CHECK(shown.members.empty());
  CHECK(shown.warnings.size() == 5);
  for (const std::string& warning : shown.warnings) {
    CHECK_THAT(warning, ContainsSubstring("not a plain path"));
  }
  CHECK_FALSE(env.service->start_set_delete(env.scan_id(), env.view().revision));
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK(fs::exists(env.root / "t/c/f3"));
  CHECK(fs::exists(env.root / "t/d/f4"));
  CHECK(fs::exists(env.root / "keep/k"));
}

TEST_CASE("a set file with a protected member: it is dropped with a warning") {
  Env env;
  env.home = env.path("h");
  test::write_file(env.root / "h/Library/x", 10);
  REQUIRE(save_delete_set(
      env.set_file, env.root.generic_string(),
      {SavedMember{.path = env.path("h/Library")}, SavedMember{.path = env.path("t/c")}}));
  env.start();
  const api::SetView shown = env.view();
  REQUIRE(shown.members.size() == 1);
  CHECK(shown.members[0].path == env.path("t/c"));
  REQUIRE(shown.warnings.size() == 1);
  CHECK_THAT(shown.warnings[0], ContainsSubstring("Library"));
}

TEST_CASE("a set file with the scan root or a place outside it: each is dropped with a warning") {
  Env env;
  REQUIRE(save_delete_set(env.set_file, env.root.generic_string(),
                          {SavedMember{.path = env.root.generic_string()},
                           SavedMember{.path = env.root.generic_string() + "x/a"},
                           SavedMember{.path = env.path("t/c")}}));
  env.start();
  const api::SetView shown = env.view();
  REQUIRE(shown.members.size() == 1);
  CHECK(shown.members[0].path == env.path("t/c"));
  REQUIRE(shown.warnings.size() == 2);
  CHECK_THAT(shown.warnings[0], ContainsSubstring("the scanned folder cannot be deleted"));
  CHECK_THAT(shown.warnings[1], ContainsSubstring("not inside the scanned folder"));
}

TEST_CASE("start-up warnings name the place below the root and go with the next set change") {
  Env env;
  REQUIRE(save_delete_set(env.set_file, env.root.generic_string(),
                          {SavedMember{.path = env.path("t/c"), .kept = {"/etc/hosts"}}}));
  env.start();
  REQUIRE(env.view().warnings.size() == 1);
  CHECK(env.view().warnings[0].starts_with("t/c was not marked to delete"));
  CHECK(env.view(true).warnings.size() == 1);
  env.add("t/c");
  CHECK(env.view().warnings.empty());
  env.restart();
  CHECK(env.view().warnings.empty());
}

TEST_CASE("a single delete drops the set entries at or inside its item") {
  Env env;
  Service& service = env.start();
  env.add("t/a");
  env.add("t/c");
  env.keep("t/a/b");
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/a")));
  service.wait_until_idle();
  CHECK(env.members() == std::vector<std::string>{env.path("t/c")});
  CHECK(load_delete_set(env.set_file, env.root.generic_string()).value().members ==
        std::vector<SavedMember>{{.path = env.path("t/c"), .kind = removal::MarkKind::folder}});
}

TEST_CASE("without delete there is no set") {
  test::TempDir temp;
  Service service(temp.path().generic_string(), disk_scanner(1), nullptr);
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  CHECK_FALSE(service.delete_set(false));
  const auto add = service.add_to_set(service.ready()->id, tree::NodeRef(0), 0);
  REQUIRE_FALSE(add);
  CHECK(add.error().error == DeleteError::off);
  CHECK_FALSE(service.status().set);
}

TEST_CASE("readers keep working while a set delete replaces the tree") {
  Env env;
  for (int i = 0; i < 200; ++i) test::write_file(env.root / "t/many" / std::to_string(i), 10);
  Service& service = env.start();
  std::atomic<bool> done{false};
  std::atomic<std::uint64_t> reads{0};
  std::atomic<std::uint64_t> wrong{0};
  std::vector<std::thread> readers;
  for (int r = 0; r < 4; ++r) {
    readers.emplace_back([&] {
      while (!done.load()) {
        const auto scan = service.ready();
        const tree::Tree& tree = *scan->tree;
        const auto map = query::treemap(tree, tree::kRoot, {.width = 400, .height = 300});
        std::uint64_t sum = 0;
        for (const tree::NodeRef child : tree.children(tree::kRoot)) sum += tree.allocated(child);
        if (sum > tree.allocated(tree::kRoot) || map.rects.empty()) wrong.fetch_add(1);
        (void)service.status();
        (void)service.set_delete_progress();
        (void)service.delete_set(false);
        reads.fetch_add(1);
      }
    });
  }
  env.add("t/many");
  env.add("t/a");
  env.keep("t/many/7");
  env.delete_set();
  done = true;
  for (std::thread& reader : readers) reader.join();
  CHECK(reads.load() > 0);
  CHECK(wrong.load() == 0);
  CHECK(service.set_delete_progress().state == DeleteState::done);
  CHECK(fs::exists(env.root / "t/many/7"));
  CHECK_FALSE(fs::exists(env.root / "t/many/8"));
}

// Every file under the root with its size, to show that an undo touches no file.
std::vector<std::pair<std::string, std::uintmax_t>> files_on_disk(const fs::path& root) {
  std::vector<std::pair<std::string, std::uintmax_t>> files;
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    if (entry.is_regular_file())
      files.emplace_back(entry.path().generic_string(), entry.file_size());
  }
  std::ranges::sort(files);
  return files;
}

std::expected<std::uint64_t, api::DeleteRefusal> undo(Service& service) {
  return service.undo_set(service.status().set->revision);
}

bool nothing_to_undo(Service& service) {
  const auto done = undo(service);
  return !done && done.error().error == DeleteError::nothing_to_undo;
}

TEST_CASE("undo of an add empties the set again; a second undo has nothing to undo") {
  Env env;
  Service& service = env.start();
  CHECK(nothing_to_undo(service));
  const std::uint64_t empty = service.status().set->revision;
  const std::uint64_t added = env.add("t/a").revision;
  CHECK(added > empty);
  const auto undone = service.undo_set(added);
  REQUIRE(undone);
  CHECK(*undone > added);
  CHECK(env.members().empty());
  CHECK(load_delete_set(env.set_file, env.root.generic_string()).value().members.empty());
  const auto again = service.undo_set(*undone);
  REQUIRE_FALSE(again);
  CHECK(again.error().error == DeleteError::nothing_to_undo);
}

TEST_CASE("undo with another revision is stale and changes nothing") {
  Env env;
  Service& service = env.start();
  env.add("t/a");
  const std::uint64_t revision = env.add("t/c").revision;
  for (const std::uint64_t other : {revision - 1, revision + 1}) {
    const auto stale = service.undo_set(other);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().error == DeleteError::stale_revision);
  }
  CHECK(service.status().set->revision == revision);
  CHECK(env.members().size() == 2);
}

TEST_CASE("twenty changes can be undone, not the twenty-first") {
  Env env;
  for (int i = 0; i < 21; ++i) test::write_file(env.root / "many" / std::format("p{}", i), 10);
  Service& service = env.start();
  for (int i = 0; i < 21; ++i) env.add(std::format("many/p{}", i));
  for (int i = 0; i < 20; ++i) REQUIRE(undo(service));
  CHECK(env.members() == std::vector<std::string>{env.path("many/p0")});
  CHECK(nothing_to_undo(service));
}

TEST_CASE("undo of a remove puts back the member with its kept item; no file changes") {
  Env env;
  Service& service = env.start();
  env.add("t");
  env.keep("t/c");
  const auto disk = files_on_disk(env.root);
  const api::SetView before = env.view();
  REQUIRE(
      service.remove_from_set(std::array{before.members[0].entry}, service.status().set->revision));
  CHECK(env.members().empty());
  REQUIRE(undo(service));
  const api::SetView after = env.view();
  REQUIRE(after.members.size() == 1);
  CHECK(after.members[0].path == env.path("t"));
  REQUIRE(after.members[0].kept.size() == 1);
  CHECK(after.members[0].kept[0].path == env.path("t/c"));
  CHECK(after.allocated == before.allocated);
  CHECK(files_on_disk(env.root) == disk);
  CHECK(load_delete_set(env.set_file, env.root.generic_string()).value().members ==
        std::vector<SavedMember>{
            {.path = env.path("t"), .kept = {env.path("t/c")}, .kind = removal::MarkKind::folder}});
}

TEST_CASE("undo of an absorb puts back the members it replaced") {
  Env env;
  Service& service = env.start();
  env.add("t/a/b");
  env.add("t/c");
  env.keep("t/a/b/f1");
  CHECK(env.add("t").absorbed == 2);
  REQUIRE(undo(service));
  std::vector<std::string> members = env.members();
  std::ranges::sort(members);
  CHECK(members == std::vector<std::string>{env.path("t/a/b"), env.path("t/c")});
  const api::SetView view = env.view();
  const auto b = std::ranges::find(view.members, env.path("t/a/b"), &api::SetMember::path);
  REQUIRE(b != view.members.end());
  REQUIRE(b->kept.size() == 1);
  CHECK(b->kept[0].path == env.path("t/a/b/f1"));
}

TEST_CASE("undo of a keep, an unkeep and a clear") {
  Env env;
  Service& service = env.start();
  env.add("t");
  env.keep("t/c");
  const std::uint64_t kept = env.view().members[0].kept[0].entry;
  REQUIRE(service.unkeep_in_set(kept, service.status().set->revision));
  REQUIRE(service.clear_set(service.status().set->revision));
  CHECK(env.members().empty());
  REQUIRE(undo(service));
  const api::SetView cleared = env.view();
  REQUIRE(cleared.members.size() == 1);
  CHECK(cleared.members[0].kept.empty());
  REQUIRE(undo(service));
  REQUIRE(env.view().members[0].kept.size() == 1);
  CHECK(env.view().members[0].kept[0].entry == kept);
  REQUIRE(undo(service));
  CHECK(env.view().members[0].kept.empty());
  REQUIRE(undo(service));
  CHECK(env.members().empty());
  CHECK(nothing_to_undo(service));
}

TEST_CASE("a clear of an empty set leaves nothing to undo") {
  Env env;
  Service& service = env.start();
  const std::uint64_t revision = service.status().set->revision;
  const auto cleared = service.clear_set(service.status().set->revision);
  REQUIRE(cleared);
  CHECK(*cleared > revision);
  CHECK(nothing_to_undo(service));
}

TEST_CASE("a remove of several entries is one change") {
  Env env;
  Service& service = env.start();
  env.add("t/a");
  env.add("t/c");
  env.add("t/d");
  const api::SetView view = env.view();
  std::vector<std::uint64_t> entries;
  for (const api::SetMember& member : view.members) {
    if (member.path != env.path("t/c")) entries.push_back(member.entry);
  }
  entries.push_back(999999);
  const auto removed = service.remove_from_set(entries, service.status().set->revision);
  REQUIRE(removed);
  CHECK(removed->removed == 2);
  CHECK(removed->revision == view.revision + 1);
  CHECK(env.members() == std::vector<std::string>{env.path("t/c")});
  REQUIRE(undo(service));
  CHECK(env.members().size() == 3);
  const auto none =
      service.remove_from_set(std::array<std::uint64_t, 1>{999999}, service.status().set->revision);
  REQUIRE_FALSE(none);
  CHECK(none.error().error == DeleteError::not_found);
}

TEST_CASE("one large group unmark and Undo preserve its neighbours, exclusions and entry IDs") {
  Env env(Answer::keep);
  std::vector<SavedMember> saved{
      {.path = env.path("t/a"), .kept = {env.path("t/a/b")}, .kind = removal::MarkKind::folder}};
  for (int i = 0; i < 1001; ++i) {
    const std::string name = std::format("batch/file-{}", i);
    test::write_text(env.root / name, "sample");
    saved.push_back({.path = env.path(name), .kind = removal::MarkKind::file});
  }
  saved.push_back({.path = env.path("gone"), .kind = removal::MarkKind::file});
  saved.push_back({.path = env.path("t/c"), .kind = removal::MarkKind::file});  // now a folder
  REQUIRE(save_delete_set(env.set_file, env.root.generic_string(), saved));
  auto& service = env.start();
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  const auto remove = [&](std::uint64_t revision, const std::string& mask) {
    return api.handle({.method = "POST",
                       .path = "/api/v1/set/remove",
                       .params = {{"revision", std::to_string(revision)}, {"selection", mask}},
                       .host = "127.0.0.1:4321",
                       .token = "test"});
  };
  const auto before = env.view();
  REQUIRE(before.members.size() == 1004);
  REQUIRE(before.present == 1002);
  const auto revision = before.revision;
  // The excluded child has its own entry number but no position in the mask.
  const auto digits = "e" + std::string(249, 'f') + "3";
  const auto group = "1004-" + digits;
  for (const auto& stale : {remove(revision, "1003-" + digits), remove(revision - 1, group)}) {
    CHECK(stale.status == 409);
    CHECK(test::error_code(stale) == "stale_revision");
  }
  CHECK(env.view().revision == revision);
  const auto removed = remove(revision, group);
  REQUIRE(removed.status == 200);
  CHECK(test::json(removed).find("removed")->number()->count == 1001);
  const auto after = env.view();
  CHECK(after.revision == revision + 1);
  REQUIRE(after.members.size() == 3);
  CHECK(after.present == 1);
  CHECK(after.kept == 1);
  const auto disk = load_delete_set(env.set_file, env.root.generic_string());
  REQUIRE(disk);
  CHECK(disk->members == std::vector<SavedMember>{saved.front(), saved[1002], saved[1003]});
  CHECK(remove(revision, group).status == 409);
  REQUIRE(service.undo_set(after.revision));
  CHECK(load_delete_set(env.set_file, env.root.generic_string())->members == saved);
  const auto restored = env.view();
  REQUIRE(restored.members.size() == before.members.size());
  for (std::size_t i = 0; i < restored.members.size(); ++i) {
    REQUIRE(restored.members[i].path == before.members[i].path);
    REQUIRE(restored.members[i].entry == before.members[i].entry);
  }
  CHECK(nothing_to_undo(service));
  // Both absent and paused members can still be explicitly unmarked.
  const auto inactive = remove(restored.revision, "1004-" + std::string(250, '0') + "c");
  REQUIRE(inactive.status == 200);
  CHECK(test::json(inactive).find("removed")->number()->count == 2);
  CHECK(env.view().members.size() == 1002);
  CHECK(env.view().kept == 1);
  CHECK(env.confirmation->asked_sets().empty());
  CHECK(test::read_text(env.root / "batch/file-1000") == "sample");
}

TEST_CASE("a place that is gone comes back as gone") {
  Env env;
  Service& service = env.start();
  env.add("t/d");
  fs::remove_all(env.root / "t/d");
  env.rescan();
  REQUIRE(service.remove_from_set(std::array{env.view().members[0].entry},
                                  service.status().set->revision));
  REQUIRE(undo(service));
  const api::SetView view = env.view();
  REQUIRE(view.members.size() == 1);
  CHECK(view.members[0].path == env.path("t/d"));
  CHECK(view.members[0].node == tree::kNoNode);
}

TEST_CASE("a set delete, a single delete of a member and a restart drop the undo steps") {
  SECTION("set delete") {
    Env env;
    Service& service = env.start();
    env.add("t/c");
    env.add("t/d");
    env.delete_set();
    REQUIRE(service.set_delete_progress().state == DeleteState::done);
    CHECK(nothing_to_undo(service));
  }
  SECTION("single delete of a member") {
    Env env;
    Service& service = env.start();
    env.add("t/c");
    REQUIRE(service.start_delete(env.scan_id(), env.node("t/c")));
    service.wait_until_idle();
    CHECK(env.members().empty());
    CHECK(nothing_to_undo(service));
  }
  SECTION("single delete outside the set keeps them") {
    Env env;
    Service& service = env.start();
    env.add("t/c");
    REQUIRE(service.start_delete(env.scan_id(), env.node("t/d")));
    service.wait_until_idle();
    REQUIRE(undo(service));
    CHECK(env.members().empty());
  }
  SECTION("restart") {
    Env env;
    env.start();
    env.add("t/c");
    Service& service = env.restart();
    CHECK(env.members().size() == 1);
    CHECK(nothing_to_undo(service));
  }
}

TEST_CASE("a cancelled set dialog keeps the undo steps") {
  Env env(Answer::keep);
  Service& service = env.start();
  env.add("t/c");
  env.delete_set();
  REQUIRE(service.set_delete_progress().state == DeleteState::cancelled);
  REQUIRE(undo(service));
  CHECK(env.members().empty());
}

}  // namespace
}  // namespace maior::server
