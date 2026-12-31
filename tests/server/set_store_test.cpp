#include "server/set_store.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "server/set_file.h"
#include "server/state_file.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

const os::DriveReview kReview{.identity = {-31, 0xfeed'1234'5678'9abcULL},
                              .creation_ticks = 133'123'456'789'012'345,
                              .account_sid = "S-1-5-21-1-2-3-101",
                              .owner_sid = "S-1-5-32-544"};

TEST_CASE("a drive review cannot be loaded as an ordinary entry on a non-drive root") {
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  REQUIRE(save_delete_set(
      file, "/r", {{.path = "/r/folder", .drive_review = kReview}, {.path = "/r/ordinary"}}));
  SetStore store(file, "/r", [](std::string_view, const auto&) { return std::nullopt; });
  const auto copy = store.copy().value();
  REQUIRE(copy.members.size() == 1);
  CHECK(copy.members.front().path == "/r/ordinary");
  CHECK(copy.warnings.size() == 1);
}

TEST_CASE("a duplicate mark cannot override a drive review or drop exclusions", "[windows]") {
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  std::vector<SavedMember> items{{.path = "Q:/Work", .kept = {"Q:/Work/Keep"}},
                                 {.path = "Q:/Work", .drive_review = kReview},
                                 {.path = "Q:/Other"}};
  SECTION("ordinary mark first") {}
  SECTION("reviewed mark first") { std::swap(items[0], items[1]); }
  REQUIRE(save_delete_set(file, "Q:/", items));
  SetStore store(file, "Q:/", [](std::string_view, const auto&) { return std::nullopt; });
  const auto copy = store.copy().value();
  REQUIRE(copy.members.size() == 1);
  CHECK(copy.members.front().path == "Q:/Other");
  CHECK(copy.warnings.size() == 1);
}

TEST_CASE("a malformed drive review blocks edits and an unverifiable one is skipped", "[windows]") {
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  const auto with_review = [](const char* invalid) {
    return std::string(R"({"format":1,"sets":[{"root":"Q:/","members":[)") +
           R"({"path":"Q:/Work","kept":[],"drive_review":)" + invalid +
           R"(},{"path":"Q:/Other","kept":[]}]}]})";
  };
  for (
      const auto* invalid :
      {"null", "false", "{}",
       R"({"volume":4294967296,"file_id":1,"creation_ticks":7,"account_sid":"S-1-1-0","owner_sid":"S-1-5-32-544"})",
       R"({"volume":1,"file_id":1.5,"creation_ticks":7,"account_sid":"S-1-1-0","owner_sid":"S-1-5-32-544"})"}) {
    const auto text = with_review(invalid);
    REQUIRE(write_state_file(file, text));
    CHECK_FALSE(load_delete_set(file, "Q:/"));
    CHECK_FALSE(save_delete_set(file, "R:/", {{.path = "R:/new"}}));
    CHECK(test::read_text(file) == text);
  }
  for (
      const auto* invalid :
      {R"({"volume":1,"file_id":1,"creation_ticks":0,"account_sid":"S-1-1-0","owner_sid":"S-1-5-32-544"})",
       R"({"volume":1,"file_id":1,"creation_ticks":7,"account_sid":"S-1-1-0","owner_sid":"S-1-1-0"})",
       R"({"volume":1,"file_id":1,"creation_ticks":7,"account_sid":"S-1-1-0","owner_sid":"a\u0000b"})"}) {
    REQUIRE(write_state_file(file, with_review(invalid)));
    SetStore store(file, "Q:/", [](std::string_view, const auto&) { return std::nullopt; });
    const auto copy = store.copy().value();
    REQUIRE(copy.members.size() == 1);
    CHECK(copy.members.front().path == "Q:/Other");
    CHECK(copy.warnings.size() == 1);
  }
}

TEST_CASE("a drive review survives another root and requires verification on return", "[windows]") {
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  auto live = kReview;
  const SetStore::Refuse verify = [&](std::string_view path,
                                      const auto& review) -> std::optional<std::string> {
    if (path == "Q:/Work" && review == live) return std::nullopt;
    return "different drive folder";
  };
  {
    SetStore a(file, "Q:/", verify);
    auto access = a.lock();
    access.set().add("Q:/Work", kReview);
    REQUIRE(access.set().keep("Q:/Work/Keep"));
    REQUIRE(access.commit());
  }
  {
    SetStore b(file, "R:/");
    auto access = b.lock();
    access.set().add("R:/Copy");
    REQUIRE(access.commit());
  }
  SetStore again(file, "Q:/", verify);
  const auto copy = again.copy().value();
  REQUIRE(copy.members.size() == 1);
  CHECK(copy.members.front().drive_review == kReview);
  REQUIRE(copy.members.front().kept.size() == 1);
  CHECK(copy.members.front().kept.front().path == "Q:/Work/Keep");
  SECTION("unverified without a callback") {
    SetStore unchecked(file, "Q:/");
    CHECK(unchecked.copy()->members.empty());
    return;
  }
  SECTION("folder replacement") { ++live.identity.file_id; }
  SECTION("file ID reuse") { ++live.creation_ticks; }
  SECTION("other account") { live.account_sid += "-4"; }
  SECTION("new owner") { live.owner_sid = "S-1-5-21-1-2-3-102"; }
  SetStore stale(file, "Q:/", verify);
  CHECK(stale.copy()->members.empty());
  CHECK(stale.copy()->warnings.size() == 1);
  CHECK(load_delete_set(file, "R:/")->members.size() == 1);
}

TEST_CASE("a drive review cannot be transferred, downgraded or restored stale", "[windows]") {
  bool valid = true;
  SetStore store(std::nullopt, "Q:/",
                 [&](std::string_view, const auto& review) -> std::optional<std::string> {
                   if (valid && review == kReview) return std::nullopt;
                   return "review is stale";
                 });
  auto access = store.lock();
  access.set().add("Q:/Work", kReview);
  REQUIRE(access.commit());
  const auto revision = access.revision();
  SECTION("alias using the same identity") {
    access.set().clear();
    access.set().add("Q:/Alias", kReview);
  }
  SECTION("downgrade to an ordinary mark") {
    access.set().clear();
    access.set().add("Q:/Work");
  }
  SECTION("review under a descendant") {
    auto other = kReview;
    ++other.identity.file_id;
    access.set().add("Q:/Other/Child", other);
  }
  SECTION("undo after the folder changed") {
    access.set().clear();
    REQUIRE(access.commit());
    valid = false;
    REQUIRE_FALSE(access.undo());
    CHECK(access.set().empty());
    CHECK(access.revision() == revision + 1);
    CHECK(access.undo_steps() == 2);
    valid = true;
    REQUIRE(access.undo());
    REQUIRE(access.set().members().size() == 1);
    CHECK(access.set().members().front().drive_review == kReview);
    return;
  }
  CHECK_FALSE(access.commit());
  CHECK(access.revision() == revision);
  REQUIRE(access.set().members().size() == 1);
  CHECK(access.set().members().front().path == "Q:/Work");
  CHECK(access.set().members().front().drive_review == kReview);
}

TEST_CASE("an exception while checking an edit preserves the previous Undo", "[windows]") {
  SetStore store(std::nullopt, "Q:/",
                 [](std::string_view, const auto&) -> std::optional<std::string> {
                   throw std::runtime_error("owner lookup failed");
                 });
  auto access = store.lock();
  access.set().add("Q:/Other");
  REQUIRE(access.commit());
  const auto before = access.revision();
  access.set().add("Q:/Work", kReview);
  CHECK_THROWS_AS(access.commit(), std::runtime_error);
  CHECK(access.revision() == before);
  CHECK(access.undo_steps() == 1);
  REQUIRE(access.set().members().size() == 1);
  CHECK(access.set().members().front().path == "Q:/Other");
  REQUIRE(access.undo());
  CHECK(access.set().empty());
}

TEST_CASE("a set change counts a revision and writes the file; a new store reads it") {
  const test::TempDir t;
  const std::filesystem::path file = t.path() / "delete-set.json";
  SetStore store(file, "/r");
  const std::uint64_t first = store.summary().revision;
  CHECK(store.summary().places == 0);
  {
    SetStore::Access access = store.lock();
    (void)access.set().add("/r/a");
    (void)access.set().keep("/r/a/k");
    (void)access.set().add("/r/b");
    CHECK(access.commit(false) == first + 1);
    CHECK(access.revision() == first + 1);
  }
  CHECK(store.summary().places == 2);
  CHECK(load_delete_set(file, "/r").value().members ==
        std::vector<SavedMember>{{.path = "/r/a", .kept = {"/r/a/k"}}, {.path = "/r/b"}});

  SetStore again(file, "/r");
  const SetStore::Copy copy = again.copy().value();
  REQUIRE(copy.members.size() == 2);
  CHECK(copy.members[0].kept.size() == 1);
  CHECK(again.summary().places == 2);
}

TEST_CASE("forget changes the revision only when it drops a place") {
  SetStore store(std::nullopt, "/r");
  {
    SetStore::Access access = store.lock();
    (void)access.set().add("/r/a");
    (void)access.commit(false);
  }
  const std::uint64_t revision = store.summary().revision;
  store.forget({"/r/b"});
  CHECK(store.summary().revision == revision);
  store.forget({"/r/a"});
  CHECK(store.summary().revision == revision + 1);
  CHECK(store.summary().places == 0);
  CHECK(store.copy().value().members.empty());
}

TEST_CASE("undo steps: at most 20, the newest first; a change without one drops them") {
  SetStore store(std::nullopt, "/r");
  SetStore::Access access = store.lock();
  for (int i = 0; i < 25; ++i) {
    (void)access.set().add(std::format("/r/p{}", i));
    (void)access.commit();
  }
  CHECK(access.undo_steps() == SetStore::kUndoSteps);
  const std::uint64_t revision = access.revision();
  REQUIRE(access.undo());
  CHECK(access.revision() == revision + 1);
  CHECK(access.set().members().size() == 24);
  CHECK(access.set().members().back().path == "/r/p23");
  (void)access.commit(false);
  CHECK(access.undo_steps() == 0);
  CHECK_FALSE(access.undo());
}

TEST_CASE("a set batch has one Undo and an external edit invalidates only this root") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  SetStore first(file, "/r"), second(file, "/r"), other(file, "/s");
  const auto initial = first.summary().revision;
  {
    auto access = first.lock();
    access.set().add("/r/a");
    access.set().keep("/r/a/k");
    access.set().add("/r/b");
    REQUIRE(access.commit() == initial + 1);
    REQUIRE(access.undo_steps() == 1);
  }
  {
    auto access = other.lock();
    access.set().add("/s/c");
    REQUIRE(access.commit());
  }
  CHECK(first.lock().undo_steps() == 1);
  {
    auto access = second.lock();
    REQUIRE(access.set().members().size() == 2);
    access.set().add("/r/c");
    REQUIRE(access.commit());
  }
  CHECK(first.summary().places == 3);
  {
    auto access = first.lock();
    CHECK(access.check(initial + 1)->error == api::DeleteError::stale_revision);
    CHECK(access.undo_steps() == 0);
    CHECK_FALSE(access.undo());
  }
  REQUIRE(other.lock().undo());
  CHECK(other.summary().places == 0);
  const auto saved = load_delete_set(file, "/r").value();
  REQUIRE(saved.members.size() == 3);
  CHECK(saved.members[0].kept == std::vector<std::string>{"/r/a/k"});
}

TEST_CASE("an edit of a third root preserves an unreadable review file and allows recovery") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  const auto a = save_delete_set(file, "/a", {{.path = "/a/m", .kept = {"/a/m/k"}}}).value();
  const auto b = save_delete_set(file, "/b", {{.path = "/b/f"}}).value();
  const auto original = test::read_text(file);
  std::string damaged = original;
  std::string reason;
  SECTION("a newer format") {
    const std::string field = "\"format\": 1";
    damaged.replace(damaged.find(field), field.size(), "\"format\": 2");
    reason = "unsupported format 2";
  }
  SECTION("an invalid exclusion under the second root") {
    const std::string field = "\"kept\": []";
    damaged.replace(damaged.find(field), field.size(), "\"kept\": [1]");
    reason = "invalid exclusion";
  }

  SetStore third(file, "/c");
  const auto revision = third.summary().revision;
  {
    // The file changes after the third window opens its draft. The write must check again.
    auto edit = third.lock();
    edit.set().add("/c/new");
    REQUIRE(write_state_file(file, damaged));
    const auto result = edit.commit();
    REQUIRE_FALSE(result);
    CHECK(result.error().error == api::DeleteError::set_unavailable);
    CHECK(result.error().message.contains(reason));
    CHECK(result.error().message.contains("keep a copy"));
    CHECK(edit.undo_steps() == 0);
    CHECK(edit.revision() == revision);
  }
  CHECK_FALSE(third.copy());
  CHECK_FALSE(third.lock().reserve_delete());
  CHECK(test::read_text(file) == damaged);

  REQUIRE(write_state_file(file, original));
  REQUIRE(third.copy());
  {
    auto edit = third.lock();
    edit.set().add("/c/new");
    REQUIRE(edit.commit());
  }
  CHECK(load_delete_set(file, "/a").value() == a);
  CHECK(load_delete_set(file, "/b").value() == b);
  CHECK(third.summary().places == 1);
}

TEST_CASE("a failed set commit publishes neither its draft nor an Undo step") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  SetStore store(file, "/r");
  const auto before = store.summary().revision;
  {
    auto access = store.lock();
    access.set().add("/r/" + std::string(4 * 1024 * 1024, 'x'));
    const auto done = access.commit();
    REQUIRE_FALSE(done);
    CHECK(done.error().error == api::DeleteError::set_full);
    CHECK(access.undo_steps() == 0);
  }
  CHECK(store.summary().revision == before);
  CHECK(store.copy().value().members.empty());
  CHECK_FALSE(std::filesystem::exists(file));
}

TEST_CASE("a failed write keeps the undoable state and every other set") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  SetStore store(file, "/r");
  {
    auto access = store.lock();
    access.set().add("/r/a");
    REQUIRE(access.commit());
  }
  REQUIRE(save_delete_set(file, "/s", {{.path = "/s/b"}}));
  const auto revision = store.summary().revision;
  const auto lock = t.path() / "delete-set.json.lock";
  std::filesystem::rename(lock, t.path() / "old-lock");
  std::filesystem::create_directory(lock);
  {
    auto access = store.lock();
    const auto done = access.undo();
    REQUIRE_FALSE(done);
    CHECK(done.error().error == api::DeleteError::set_unavailable);
    CHECK(access.undo_steps() == 1);
    CHECK(access.revision() == revision);
    CHECK(access.set().members().size() == 1);
  }
  CHECK(load_delete_set(file, "/r").value().members.size() == 1);
  CHECK(load_delete_set(file, "/s").value().members.size() == 1);
}

TEST_CASE("a set with more entries than can be loaded never drops just its exclusions") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  SavedMember member{.path = "/r/a"};
  member.kept.resize(removal::kMaxSetEntries, "/r/a/k");
  REQUIRE(save_delete_set(file, "/r", {member}));
  SetStore store(file, "/r");
  CHECK_FALSE(store.copy());
  auto access = store.lock();
  CHECK(access.check(access.revision())->error == api::DeleteError::set_unavailable);
}

TEST_CASE("sets at two Windows drive roots keep their own members and exclusions", "[windows]") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  for (const std::string root : {"C:/", "D:/"}) {
    REQUIRE(save_delete_set(file, root, {{.path = root + "a", .kept = {root + "a/k"}}}));
  }
  for (const std::string root : {"C:/", "D:/"}) {
    SetStore store(file, root);
    const auto copy = store.copy().value();
    REQUIRE(copy.members.size() == 1);
    REQUIRE(copy.members[0].kept.size() == 1);
    CHECK(copy.members[0].kept[0].path == root + "a/k");
  }
}

}  // namespace
}  // namespace maior::server
