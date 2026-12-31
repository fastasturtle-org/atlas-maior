#if defined(__APPLE__)
#include <fcntl.h>
#endif

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory_resource>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "query/node.h"
#include "query/treemap.h"
#include "scan/os.h"
#include "server/scan_tree.h"
#include "server/service.h"
#include "server/system.h"
#include "support/counting_memory.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json_value.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using api::DeleteError;
using api::DeleteState;
using Catch::Matchers::ContainsSubstring;
using removal::Answer;

using FakeConfirmation = test::FakeConfirmation;
using Scans = test::HeldScans;

struct Env {
  explicit Env(Answer answer = Answer::remove)
      : confirmation(std::make_shared<FakeConfirmation>(answer)) {
    test::write_file(root / "t/a/b/f1", 5000);
    test::write_file(root / "t/a/f2", 300);
    test::write_file(root / "t/c/f3", 70);
    test::write_file(root / "keep/k", 100);
  }

  Service& start() {
    service.emplace(
        root.generic_string(), scans.scanner(), [](const std::string&) { return true; }, nullptr,
        DeleteOptions{.confirmation = confirmation,
                      .home = "/nonexistent-home",
                      .memory = memory,
                      .log_file = log_file});
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
    REQUIRE(service->ready());
    return *service;
  }

  [[nodiscard]] tree::NodeRef node(const std::string& relative) const {
    const auto found = query::resolve(*service->ready()->tree, (root / relative).generic_string());
    REQUIRE(found);
    return *found;
  }

  [[nodiscard]] std::uint64_t scan_id() const { return service->ready()->id; }

  test::TempDir temp;
  fs::path root = fs::canonical(temp.path());
  Scans scans;
  std::shared_ptr<FakeConfirmation> confirmation;
  std::pmr::memory_resource* memory = std::pmr::get_default_resource();
  test::TempDir state;
  std::optional<fs::path> log_file = fs::canonical(state.path()) / "deletes.log";
  std::optional<Service> service;
};

std::vector<JsonValue> log_lines(const fs::path& file) {
  std::vector<JsonValue> lines;
  const std::string text = fs::exists(file) ? test::read_text(file) : std::string();
  for (std::size_t at = 0; at < text.size();) {
    const std::size_t end = text.find('\n', at);
    auto line = parse_json(std::string_view(text).substr(at, end - at));
    REQUIRE(line);
    lines.push_back(std::move(*line));
    at = end + 1;
  }
  return lines;
}

TEST_CASE("a confirmed delete removes the folder and updates the tree") {
  Env env;
  Service& service = env.start();
  const auto before = service.ready();
  const tree::Tree& old = *before->tree;
  const tree::NodeRef t = env.node("t");
  const tree::NodeRef a = env.node("t/a");
  const std::uint64_t root_bytes = old.allocated(tree::kRoot);
  const std::uint64_t a_bytes = old.allocated(a);

  REQUIRE(service.start_delete(before->id, a));
  service.wait_until_idle();

  const auto asked = env.confirmation->asked();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].path == (env.root / "t/a").generic_string());
  CHECK(asked[0].dir);
  CHECK(asked[0].allocated == a_bytes);
  CHECK(asked[0].files == 2);

  const api::DeleteProgress progress = service.delete_progress();
  CHECK(progress.state == DeleteState::done);
  CHECK(progress.errors == 0);
  CHECK(progress.removed_files == 2);
  CHECK(progress.total_files == 2);
  CHECK(progress.total_bytes == a_bytes);
  CHECK(progress.removed_bytes == a_bytes);
  CHECK_FALSE(fs::exists(env.root / "t/a"));
  CHECK(fs::exists(env.root / "t/c/f3"));

  const auto after = service.ready();
  REQUIRE(progress.new_scan_id);
  CHECK(*progress.new_scan_id == after->id);
  CHECK(after->id != before->id);
  const tree::Tree& tree = *after->tree;
  CHECK(tree.path(progress.parent) == (env.root / "t").generic_string());
  CHECK(tree.allocated(tree::kRoot) == root_bytes - a_bytes);
  CHECK(tree.files(tree::kRoot) == 2);
  CHECK(tree.allocated(progress.parent) == old.allocated(t) - a_bytes);
  CHECK(tree.files(progress.parent) == 1);
  CHECK(tree.dirs(progress.parent) == 1);
  CHECK_FALSE(query::resolve(tree, (env.root / "t/a").generic_string()));
  CHECK(after->stats.files == 2);
  CHECK(after->stats.allocated == tree.allocated(tree::kRoot));

  const query::TreemapResult map =
      query::treemap(tree, progress.parent, {.width = 800, .height = 600, .min_px = 0});
  for (const query::MapRect& rect : map.rects) {
    if (rect.node != tree::kNoNode) CHECK(tree.name(rect.node) != "a");
  }
  CHECK(map.rects.size() == 3);  // t, c, f3
  // A request that took the old tree still has it whole.
  CHECK(before->tree->allocated(a) == a_bytes);
  CHECK(service.status().delete_state == DeleteState::done);
}

#if defined(__APPLE__)
TEST_CASE("the surviving APFS clone regains its full allocation after a test deletion") {
  Env env;
  const auto source = env.root / "t/a/b/f1";
  const auto copy = env.root / "copy";
  if (!os::clone_at(AT_FDCWD, source.string(), AT_FDCWD, copy.string())) SKIP("no clone support");
  const auto bytes = test::allocated_bytes(source);
  auto& service = env.start();
  REQUIRE(service.ready()->stats.shared_clones);
  CHECK(service.ready()->tree->allocated(env.node("copy")) == bytes / 2);
  REQUIRE(service.start_delete(env.scan_id(), env.node("copy")));
  service.wait_until_idle();
  REQUIRE(service.ready());
  CHECK_FALSE(service.ready()->stats.shared_clones);
  CHECK(service.ready()->tree->allocated(env.node("t/a/b/f1")) == bytes);
}
#endif

TEST_CASE("a folder with a complete hard link group needs no follow-up scan") {
  Env env;
  fs::create_hard_link(env.root / "t/a/b/f1", env.root / "t/a/alias");
  fs::create_hard_link(env.root / "t/c/f3", env.root / "z");
  auto& service = env.start();
  const auto before = env.scan_id();
  REQUIRE(service.ready()->tree->has_hard_links(env.node("t/a")));
  REQUIRE(service.start_delete(before, env.node("t/a")));
  service.wait_until_idle();
  REQUIRE(service.delete_progress().state == DeleteState::done);
  CHECK(env.scan_id() == before + 1);
  CHECK_FALSE(fs::exists(env.root / "t/a"));
  CHECK(service.ready()->tree->has_hard_links(env.node("t/c")));
  CHECK(service.ready()->tree->logical(env.node("z")) == 0);
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/c")));
  service.wait_until_idle();
  CHECK(service.ready()->tree->logical(env.node("z")) == 70);
}

TEST_CASE("deleting the credited hard link returns the bytes to the other name") {
  Env env;
  const auto owner = env.root / "first";
  const auto survivor = env.root / "t/a/b/f1";
  fs::create_hard_link(survivor, owner);
  const auto bytes = test::allocated_bytes(survivor);
  auto& service = env.start();
  REQUIRE(service.ready()->tree->allocated(env.node("first")) == bytes);
  REQUIRE(service.ready()->tree->logical(env.node("t/a/b/f1")) == 0);
  const auto before = service.ready()->stats.logical;
  REQUIRE(service.start_delete(env.scan_id(), env.node("first")));
  service.wait_until_idle();
  CHECK(service.delete_progress().state == DeleteState::done);
  CHECK_FALSE(fs::exists(owner));
  CHECK(service.ready()->stats.logical == before);
  CHECK(service.ready()->tree->allocated(env.node("t/a/b/f1")) == bytes);
  CHECK(service.ready()->tree->logical(env.node("t/a/b/f1")) == 5000);
  const auto fresh = scan(env.root, {});
  REQUIRE(fresh);
  CHECK(service.ready()->stats.allocated == fresh->root().total.allocated);
  CHECK(service.ready()->stats.logical == fresh->root().total.logical);
  CHECK(service.ready()->stats.files == fresh->root().total.files);
}

TEST_CASE("a hard link keeps its bytes when the follow-up scan stops or fails") {
  const bool cancel = GENERATE(true, false);
  Env env;
  const auto file = env.root / "t/a/b/f1";
  fs::create_hard_link(file, env.root / "first");
  const auto bytes = test::allocated_bytes(file);
  std::shared_ptr<const api::ReadyScan> pruned;
  const ScanFunction scan = [&](const std::string& root, ScanProgress& progress,
                                std::stop_token stop) -> std::expected<ScanOutcome, std::string> {
    pruned = env.service->ready();
    if (!pruned) return disk_scanner(2)(root, progress, stop);
    if (cancel) (void)env.service->cancel_scan();
    return std::unexpected("follow-up scan unavailable");
  };
  auto& service = env.service.emplace(env.root.generic_string(), scan, nullptr, nullptr,
                                      DeleteOptions{.confirmation = env.confirmation});
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  REQUIRE(service.ready());
  const auto original = service.ready();
  REQUIRE(original->tree->logical(env.node("t/a/b/f1")) == 0);
  REQUIRE(service.start_delete(env.scan_id(), env.node("first")));
  service.wait_until_idle();
  REQUIRE(pruned);
  REQUIRE(service.ready() == pruned);
  CHECK(service.status().cancelled == cancel);
  CHECK(service.status().state == (cancel ? api::ScanState::ready : api::ScanState::failed));
  CHECK(pruned->stats.logical == original->stats.logical);
  CHECK(pruned->stats.allocated == original->stats.allocated);
  CHECK(pruned->tree->logical(env.node("t/a/b/f1")) == 5000);
  CHECK(pruned->tree->allocated(env.node("t/a/b/f1")) == bytes);
}

TEST_CASE("a changed hard link fails the check before confirmation") {
  Env env;
  const auto file = env.root / "t/a/b/f1";
  const auto alias = env.root / "z";
  fs::create_hard_link(file, alias);
  test::set_modified_time(file, 1'600'000'000);
  auto& service = env.start();
  SECTION("another file with matching size and time") {
    fs::remove(alias);
    test::write_file(alias, 5000);
    fs::create_hard_link(alias, env.root / "replacement");
    test::set_modified_time(alias, 1'600'000'000);
  }
  SECTION("another size with matching identity and time") {
    test::write_file(alias, 5001);
    test::set_modified_time(alias, 1'600'000'000);
  }
  SECTION("another time with matching identity and size") {
    test::set_modified_time(alias, 1'600'000'200);
  }
  const auto result = service.start_delete(env.scan_id(), env.node("z"));
  REQUIRE_FALSE(result);
  CHECK(result.error().error == DeleteError::changed);
  CHECK(env.confirmation->asked().empty());
  CHECK(fs::exists(alias));
}

TEST_CASE("a folder that was not entered keeps its mark after a delete elsewhere") {
  Env env;
  const std::string keep = (env.root / "keep").generic_string();
  const ScanFunction marking = [&](const std::string& root, ScanProgress& progress,
                                   std::stop_token stop) {
    auto outcome = disk_scanner(2)(root, progress, std::move(stop));
    if (outcome) outcome->not_entered = nodes_of(outcome->tree, std::vector{keep});
    return outcome;
  };
  Service service(env.root.generic_string(), marking, nullptr, nullptr,
                  DeleteOptions{.confirmation = env.confirmation, .home = "/nonexistent-home"});
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  const auto before = service.ready();
  REQUIRE(before->not_entered.size() == 1);
  CHECK(before->tree->path(before->not_entered[0]) == keep);
  const auto a = query::resolve(*before->tree, (env.root / "t/a").generic_string());
  REQUIRE(a);
  REQUIRE(service.start_delete(before->id, *a));
  service.wait_until_idle();
  const auto after = service.ready();
  REQUIRE(after->id != before->id);
  REQUIRE(after->not_entered.size() == 1);
  CHECK(after->tree->path(after->not_entered[0]) == keep);
  CHECK(after->is_not_entered(after->not_entered[0]));
}

TEST_CASE("a confirmed delete of a single file") {
  Env env;
  Service& service = env.start();
  REQUIRE(service.start_delete(env.scan_id(), env.node("keep/k")));
  service.wait_until_idle();
  CHECK(service.delete_progress().state == DeleteState::done);
  CHECK_FALSE(fs::exists(env.root / "keep/k"));
  CHECK(fs::exists(env.root / "keep"));
}

TEST_CASE("cancel and time-out leave everything in place") {
  Env env(Answer::keep);
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  REQUIRE(service.start_delete(id, env.node("t")));
  service.wait_until_idle();
  CHECK(service.delete_progress().state == DeleteState::cancelled);
  CHECK(service.delete_progress().removed_files == 0);
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK(env.scan_id() == id);
}

TEST_CASE("delete is off without its options") {
  test::TempDir temp;
  Service service(temp.path().generic_string(), disk_scanner(1), nullptr);
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  const auto refused = service.start_delete(service.ready()->id, tree::NodeRef(0));
  REQUIRE_FALSE(refused);
  CHECK(refused.error().error == DeleteError::off);
  CHECK_FALSE(service.delete_enabled());
}

TEST_CASE("one delete at a time, and no rescan meanwhile") {
  Env env;
  Service& service = env.start();
  env.confirmation->hold();
  const std::uint64_t id = env.scan_id();
  REQUIRE(service.start_delete(id, env.node("t/a"), 123));
  env.confirmation->wait_asked(1);
  CHECK(service.delete_progress().state == DeleteState::confirming);
  CHECK(service.delete_progress().attempt == 123);
  CHECK(service.set_delete_progress().busy);
  CHECK(service.status().delete_state == DeleteState::confirming);

  const auto second = service.start_delete(id, env.node("t/c"), 124);
  REQUIRE_FALSE(second);
  CHECK(second.error().error == DeleteError::delete_running);
  CHECK(service.start_rescan() == api::RescanStart::delete_running);

  env.confirmation->let_go();
  service.wait_until_idle();
  CHECK(service.delete_progress().state == DeleteState::done);
  CHECK(service.delete_progress().attempt == 123);
  CHECK_FALSE(service.delete_progress().busy);
  CHECK(fs::exists(env.root / "t/c/f3"));
}

TEST_CASE("no delete while a scan runs") {
  Env env;
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  const tree::NodeRef t = env.node("t");
  env.scans.hold();
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  const auto refused = service.start_delete(id, t);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().error == DeleteError::scan_running);
  env.scans.let_go();
  service.wait_until_idle();
  CHECK(env.confirmation->asked().empty());
}

TEST_CASE("refusals before the dialog") {
  Env env;
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();

  const auto stale = service.start_delete(id + 1, env.node("t"));
  REQUIRE_FALSE(stale);
  CHECK(stale.error().error == DeleteError::stale_scan);
  CHECK(stale.error().scan_id == id);

  const auto missing = service.start_delete(id, tree::NodeRef(100000));
  REQUIRE_FALSE(missing);
  CHECK(missing.error().error == DeleteError::not_found);

  const auto root = service.start_delete(id, tree::kRoot);
  REQUIRE_FALSE(root);
  CHECK(root.error().error == DeleteError::protected_item);
  CHECK_THAT(root.error().message, ContainsSubstring("the scanned folder"));

  test::write_file(env.root / "t/c/f3", 71);
  const auto changed = service.start_delete(id, env.node("t/c/f3"));
  REQUIRE_FALSE(changed);
  CHECK(changed.error().error == DeleteError::changed);

  fs::rename(env.root / "t/c", env.root / "t/c-moved");
  fs::create_directory_symlink(env.root / "t/c-moved", env.root / "t/c");
  const auto link = service.start_delete(id, env.node("t/c/f3"));
  REQUIRE_FALSE(link);
  CHECK(link.error().error == DeleteError::changed);

  CHECK(env.confirmation->asked().empty());
  CHECK(fs::exists(env.root / "t/c-moved/f3"));
  // A refusal does not block the next delete.
  REQUIRE(service.start_delete(id, env.node("keep")));
  service.wait_until_idle();
  CHECK(service.delete_progress().state == DeleteState::done);
}

TEST_CASE("a replacement folder or ancestor cannot reach the confirmation") {
  Env env(Answer::keep);
  Service& service = env.start();
  const auto folder = env.node("t/a");
  const auto file = env.node("t/a/f2");
  fs::rename(env.root / "t/a", env.root / "t/old");
  fs::create_directory(env.root / "t/a");
  // Move the original file back, so its own size, time and file ID all still match.
  fs::rename(env.root / "t/old/f2", env.root / "t/a/f2");
  for (const auto node : {folder, file}) {
    const auto request = service.start_delete(env.scan_id(), node);
    REQUIRE_FALSE(request);
    CHECK(request.error().error == DeleteError::changed);
  }
  CHECK(env.confirmation->asked().empty());
  CHECK(fs::exists(env.root / "t/a/f2"));
  CHECK(fs::exists(env.root / "t/old/b/f1"));
}

TEST_CASE("a replacement scan root invalidates even an unchanged subtree") {
  Env env(Answer::keep);
  env.root /= "scan";
  test::write_file(env.root / "d/file", 8);
  Service& service = env.start();
  const auto folder = env.node("d");
  fs::rename(env.root, env.root.parent_path() / "previous");
  fs::create_directory(env.root);
  fs::rename(env.root.parent_path() / "previous/d", env.root / "d");
  const auto request = service.start_delete(env.scan_id(), folder);
  REQUIRE_FALSE(request);
  CHECK(request.error().error == DeleteError::changed);
  CHECK(env.confirmation->asked().empty());
  CHECK(fs::exists(env.root / "d/file"));
}

TEST_CASE("a pruned tree retains the identities of the remaining folders") {
  Env env;
  Service& service = env.start();
  const auto previous = service.ready()->tree->folder_identity(env.node("t/c"));
  REQUIRE(previous);
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/a")));
  service.wait_until_idle();
  REQUIRE(service.delete_progress().state == DeleteState::done);
  const auto remaining = env.node("t/c");
  REQUIRE(service.ready()->tree->folder_identity(remaining) == previous);
  fs::rename(env.root / "t/c", env.root / "t/old");
  fs::create_directory(env.root / "t/c");
  const auto request = service.start_delete(env.scan_id(), remaining);
  REQUIRE_FALSE(request);
  CHECK(request.error().error == DeleteError::changed);
  CHECK(env.confirmation->asked().size() == 1);
}

TEST_CASE("an item swapped during the dialog is not removed") {
  Env env;
  Service& service = env.start();
  env.confirmation->before_answer([&] {
    fs::rename(env.root / "t", env.root / "t-old");
    test::write_file(env.root / "t/new", 10);
  });
  REQUIRE(service.start_delete(env.scan_id(), env.node("t")));
  service.wait_until_idle();
  const api::DeleteProgress progress = service.delete_progress();
  CHECK(progress.state == DeleteState::failed);
  REQUIRE(progress.problem);
  CHECK_THAT(*progress.problem, ContainsSubstring("replaced"));
  CHECK(fs::exists(env.root / "t/new"));
  CHECK(fs::exists(env.root / "t-old/a/b/f1"));
}

TEST_CASE("a failure after the removal ends the job as failed and rescans") {
  Env env;
  test::FailingMemory failing;
  env.memory = &failing;
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  REQUIRE(service.start_delete(id, env.node("t/a")));
  service.wait_until_idle();
  const api::DeleteProgress progress = service.delete_progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK(progress.rescan);
  REQUIRE(progress.problem);
  CHECK_THAT(*progress.problem, ContainsSubstring("after the removal"));
  CHECK_FALSE(fs::exists(env.root / "t/a"));
  CHECK(env.scan_id() > id);
  CHECK_FALSE(query::resolve(*service.ready()->tree, (env.root / "t/a").generic_string()));
}

TEST_CASE("a failure before the removal ends the job as failed and removes nothing") {
  Env env;
  env.confirmation->before_answer([] { throw std::runtime_error("no dialog"); });
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  REQUIRE(service.start_delete(id, env.node("t/a")));
  service.wait_until_idle();
  const api::DeleteProgress progress = service.delete_progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK_FALSE(progress.rescan);
  REQUIRE(progress.problem);
  CHECK_THAT(*progress.problem, ContainsSubstring("no dialog"));
  CHECK(fs::exists(env.root / "t/a/b/f1"));
  CHECK(env.scan_id() == id);
}

// [posix]: a locked folder (mode 000) makes the partial failure.
TEST_CASE("a partial failure reports the errors and rescans", "[posix]") {
  Env env;
  test::write_file(env.root / "t/locked/x", 10);
  Service& service = env.start();
  const std::uint64_t id = env.scan_id();
  fs::permissions(env.root / "t/locked", fs::perms::none);
  REQUIRE(service.start_delete(id, env.node("t")));
  service.wait_until_idle();
  fs::permissions(env.root / "t/locked", fs::perms::owner_all);

  const api::DeleteProgress progress = service.delete_progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK(progress.errors == 1);
  CHECK(progress.denied == 1);
  CHECK(progress.locked == 0);
  REQUIRE(progress.messages.size() == 1);
  CHECK_THAT(progress.messages[0], ContainsSubstring("t/locked"));
  CHECK(progress.rescan);
  CHECK_FALSE(progress.new_scan_id);
  CHECK(fs::exists(env.root / "t/locked/x"));
  CHECK_FALSE(fs::exists(env.root / "t/a"));
  // The rescan made a new tree of what is left.
  CHECK(env.scan_id() > id);
  const tree::Tree& tree = *service.ready()->tree;
  CHECK(query::resolve(tree, (env.root / "t/locked").generic_string()));
  CHECK_FALSE(query::resolve(tree, (env.root / "t/a").generic_string()));
}

TEST_CASE("a stop of the server during the dialog removes nothing") {
  Env env;
  env.start();
  env.confirmation->hold();
  REQUIRE(env.service->start_delete(env.scan_id(), env.node("t")));
  env.confirmation->wait_asked(1);
  env.service.reset();
  CHECK(fs::exists(env.root / "t/a/b/f1"));
}

// [posix]: a locked folder (mode 000) makes the failed delete.
TEST_CASE("each delete that reaches the disk adds one line to the delete log", "[posix]") {
  Env env;
  test::write_file(env.root / "t/locked/x", 10);
  Service& service = env.start();
  const std::uint64_t a_bytes = service.ready()->tree->allocated(env.node("t/a"));
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/a")));
  service.wait_until_idle();
  CHECK_FALSE(service.delete_progress().log_error);

  fs::permissions(env.root / "t/locked", fs::perms::none);
  REQUIRE(service.start_delete(env.scan_id(), env.node("t")));
  service.wait_until_idle();
  fs::permissions(env.root / "t/locked", fs::perms::owner_all);

  const std::vector<JsonValue> lines = log_lines(*env.log_file);
  REQUIRE(lines.size() == 2);
  CHECK(*lines[0].find("path")->string() == (env.root / "t/a").generic_string());
  CHECK(lines[0].find("bytes")->number()->count == a_bytes);
  CHECK(lines[0].find("files")->number()->count == 2);
  CHECK(*lines[0].find("result")->string() == "done");
  CHECK(lines[0].find("time")->string()->ends_with("Z"));
  CHECK(lines[0].find("set_places") == nullptr);
  CHECK(*lines[1].find("path")->string() == (env.root / "t").generic_string());
  CHECK(*lines[1].find("result")->string() ==
        "partial: 1 of 2 files removed, errors: 1 (permission denied: 1)");
}

TEST_CASE("a cancelled delete adds no line, a changed item a skipped one") {
  Env env(Answer::keep);
  Service& service = env.start();
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/a")));
  service.wait_until_idle();
  CHECK(log_lines(*env.log_file).empty());

  Env swapped;
  swapped.start();
  swapped.confirmation->before_answer([&] {
    fs::rename(swapped.root / "t", swapped.root / "t-old");
    test::write_file(swapped.root / "t/new", 10);
  });
  REQUIRE(swapped.service->start_delete(swapped.scan_id(), swapped.node("t")));
  swapped.service->wait_until_idle();
  const std::vector<JsonValue> lines = log_lines(*swapped.log_file);
  REQUIRE(lines.size() == 1);
  CHECK_THAT(*lines[0].find("result")->string(), ContainsSubstring("skipped: "));
  CHECK_THAT(*lines[0].find("result")->string(), ContainsSubstring("nothing was removed"));
  CHECK(lines[0].find("files")->number()->count == 0);
}

TEST_CASE("a log that cannot be written fails no delete; the result says so") {
  Env env;
  test::write_text(env.state.path() / "file", "x");
  env.log_file = fs::canonical(env.state.path()) / "file/deletes.log";
  Service& service = env.start();
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/a")));
  service.wait_until_idle();
  const api::DeleteProgress progress = service.delete_progress();
  CHECK(progress.state == DeleteState::done);
  CHECK_FALSE(fs::exists(env.root / "t/a"));
  REQUIRE(progress.log_error);
  CHECK_THAT(*progress.log_error, ContainsSubstring("the delete log was not written"));
}

TEST_CASE("a skipped item stays in progress until the log result is known") {
  Env env;
  const auto scan = env.start().ready();
  const auto node = env.node("t");
  const auto parent = scan->tree->folder_identity(tree::kRoot);
  REQUIRE(parent);
  const removal::TreeItem item{.root = env.root.generic_string(),
                               .names = {"t"},
                               .dir = true,
                               .folder = scan->tree->folder_identity(node),
                               .parents = {*parent}};
  auto target = removal::open_target(item, {});
  REQUIRE(target);
  DeleteJob job(scan, node, std::move(*target), item);
  env.confirmation->before_answer([&] { fs::rename(env.root / "t", env.root / "t-old"); });
  REQUIRE(job.run(*env.confirmation, {}) == JobEnd::failed);
  const auto lines = job.take_log_lines({});
  REQUIRE(lines.size() == 1);
  CHECK_THAT(lines.front().result, ContainsSubstring("skipped: "));
  CHECK(job.progress().state == DeleteState::confirming);
  job.set_log_error("cannot write the log");
  job.finish_failed(false);
  const auto progress = job.progress();
  CHECK(progress.state == DeleteState::failed);
  CHECK(progress.removed_files == 0);
  REQUIRE(progress.problem);
  CHECK_THAT(*progress.problem, ContainsSubstring("nothing was removed"));
  CHECK(progress.log_error == "cannot write the log");
}

TEST_CASE("readers keep working while a delete replaces the tree") {
  Env env;
  for (int i = 0; i < 200; ++i) test::write_file(env.root / "t/many" / std::to_string(i), 10);
  Service& service = env.start();
  std::atomic<bool> done{false};
  std::atomic<std::uint64_t> reads{0};
  std::atomic<std::uint64_t> wrong{0};  // Catch assertions are for the main thread only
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
        (void)service.delete_progress();
        reads.fetch_add(1);
      }
    });
  }
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/many")));
  service.wait_until_idle();
  REQUIRE(service.start_delete(env.scan_id(), env.node("t/a")));
  service.wait_until_idle();
  done = true;
  for (std::thread& reader : readers) reader.join();
  CHECK(reads.load() > 0);
  CHECK(wrong.load() == 0);
  CHECK(service.delete_progress().state == DeleteState::done);
  CHECK_FALSE(fs::exists(env.root / "t/many"));
}

}  // namespace
}  // namespace maior::server
