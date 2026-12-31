#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>

#include "api/api.h"
#include "query/node.h"
#include "server/service.h"
#include "server/set_file.h"
#include "support/counting_memory.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/sample_tree.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

// Fail a single launch, leaving all other workers and their stop tokens real.
struct Workers {
  std::atomic<int> starts{0};
  std::atomic<int> fail{0};

  Service::Launch launcher() {
    return [this](Service::Work task) {
      if (++starts == fail)
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
      return std::jthread(std::move(task));
    };
  }
};

ScanOutcome complete(const std::string&, ScanProgress&, std::stop_token) {
  return ScanOutcome{.tree = test::sample_tree()};
}

TEST_CASE("a failed initial launch is visible and the first scan can be retried", "[startup]") {
  Workers workers;
  workers.fail = 1;
  Service service("/r", complete, nullptr, nullptr, {}, {}, {}, {}, false, workers.launcher());
  service.start_initial_scan();
  service.wait_until_idle();
  const auto status = service.status();
  CHECK(status.state == api::ScanState::failed);
  CHECK_FALSE(status.scanning);
  REQUIRE(status.error);
  CHECK(status.error->contains("could not start the first scan"));
  CHECK(workers.starts == 1);
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::ready);
}

TEST_CASE("a failed scan launch leaves the previous scan and permits a retry", "[startup]") {
  Workers workers;
  Service service("/r", complete, nullptr, nullptr, {}, {}, {}, {}, false, workers.launcher());
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  const auto rescan = [&] {
    return api.handle(
        {.method = "POST", .path = "/api/v1/rescan", .host = "localhost:4321", .token = "test"});
  };
  for (int i = 0; i < 2; ++i) {
    const auto old = service.ready();
    workers.fail = workers.starts + 1;
    const auto response = rescan();
    CHECK(response.status == 500);
    CHECK(response.body.contains(R"("error":"internal")"));
    CHECK_FALSE(service.cancel_scan());
    CHECK_FALSE(service.status().scanning);
    service.wait_until_idle();
    CHECK(service.ready() == old);
    REQUIRE(rescan().status == 202);
    service.wait_until_idle();
    REQUIRE(service.ready());
    CHECK(service.ready() != old);
  }
}

TEST_CASE("a failed preview launch leaves a ready scan and allows another save", "[startup]") {
  const test::TempDir temp;
  CacheOptions cache{.file = temp.path() / "cache" / "test.shape", .key = 42};
  Workers workers;
  workers.fail = 2;
  Service service("/r", complete, nullptr, nullptr, {}, {}, {}, cache, false, workers.launcher());
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  CHECK(workers.starts == 2);
  const auto first = service.ready();
  REQUIRE(first);
  CHECK(service.status().state == api::ScanState::ready);
  CHECK_FALSE(service.status().last_scan_saved);
  CHECK_FALSE(fs::exists(cache.file));
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  CHECK(service.ready() != first);
  CHECK(service.status().last_scan_saved);
  CHECK(fs::exists(cache.file));
}

TEST_CASE("a failed delete launch releases its reservation without claiming an attempt",
          "[startup]") {
  const bool batch = GENERATE(false, true);
  const test::TempDir temp;
  const auto root = fs::canonical(temp.path()) / "root";
  const auto file = root / "items" / "example.txt";
  const auto marks = temp.path() / "state" / "marks.json";
  test::write_file(file, 128);
  auto confirmation = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Workers workers;
  test::HeldScans scans;
  Service service(root.generic_string(), scans.scanner(), nullptr, nullptr,
                  DeleteOptions{.confirmation = confirmation, .home = "/unused", .set_file = marks},
                  {}, {}, {}, false, workers.launcher());
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  const auto scan = service.ready();
  REQUIRE(scan);
  const auto node = query::resolve(*scan->tree, file.generic_string());
  REQUIRE(node);
  const auto empty = batch ? service.start_set_delete(scan->id, service.status().set->revision, 9)
                           : service.start_delete(scan->id, tree::kRoot, 9);
  REQUIRE_FALSE(empty);
  CHECK(empty.error().error ==
        (batch ? api::DeleteError::set_empty : api::DeleteError::protected_item));
  CHECK_FALSE(service.delete_progress().busy);
  const auto mark = service.add_to_set(scan->id, *node, service.status().set->revision);
  REQUIRE(mark);
  const auto saved = load_delete_set(marks, root.generic_string());
  REQUIRE(saved);
  const auto submit = [&](std::uint64_t attempt) {
    return batch ? service.start_set_delete(scan->id, mark->revision, attempt)
                 : service.start_delete(scan->id, *node, attempt);
  };
  const auto asked = [&] {
    return confirmation->asked().size() + confirmation->asked_sets().size();
  };
  const auto last_attempt = [&] {
    return batch ? service.set_delete_progress().attempt : service.delete_progress().attempt;
  };
  // Invalid requests are rejected before reserving a worker.
  const auto refused = batch ? service.start_set_delete(scan->id, mark->revision + 1, 10)
                             : service.start_delete(scan->id, tree::kNoNode, 10);
  CHECK_FALSE(refused);
  CHECK_FALSE(service.delete_progress().busy);
  REQUIRE(submit(11));
  service.wait_until_idle();
  REQUIRE(last_attempt() == 11);
  workers.fail = workers.starts + 1;
  CHECK_THROWS_AS(submit(12), std::system_error);
  CHECK_FALSE(service.delete_progress().busy);
  CHECK_FALSE(service.set_delete_progress().busy);
  service.wait_until_idle();
  CHECK(asked() == 1);
  CHECK(last_attempt() == 11);
  CHECK(service.ready() == scan);
  CHECK(service.status().set->revision == mark->revision);
  CHECK(reserve_delete_set(marks, root.generic_string(), *saved).has_value());
  workers.fail = workers.starts + 1;
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  const auto failed =
      api.handle({.method = "POST",
                  .path = batch ? "/api/v1/set/delete" : "/api/v1/delete",
                  .params = {{"scan", std::to_string(scan->id)},
                             {batch ? "revision" : "id",
                              std::to_string(batch ? mark->revision : node->value())},
                             {"attempt", "12"}},
                  .host = "localhost:4321",
                  .token = "test"});
  CHECK(failed.status == 500);
  CHECK(last_attempt() == 11);
  CHECK(asked() == 1);
  CHECK_FALSE(service.delete_progress().busy);
  REQUIRE(submit(13));
  service.wait_until_idle();
  CHECK(asked() == 2);
  CHECK(last_attempt() == 13);
  CHECK(fs::exists(file));
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  CHECK(service.ready() != scan);
}

TEST_CASE("a failed follow-up scan launch is reported without retrying the delete", "[startup]") {
  const bool batch = GENERATE(false, true);
  const bool partial = GENERATE(false, true);
  CAPTURE(batch, partial);
  const test::TempDir temp;
  const auto root = fs::canonical(temp.path()) / "root";
  const auto items = root / "items";
  const auto locked = items / "locked";
  test::write_file(items / "example.txt", 128);
  if (partial) test::write_file(locked / "held.txt", 128);
  auto confirmation = std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  Workers workers;
  test::HeldScans scans;
  // Either one entry cannot be removed or pruning the tree throws after removal.
  test::FailingMemory failing;
  DeleteOptions options{.confirmation = confirmation,
                        .home = "/unused",
                        .set_file = temp.path() / "state" / "marks.json"};
  if (!partial) options.memory = &failing;
  Service service(root.generic_string(), scans.scanner(), nullptr, nullptr, options, {}, {}, {},
                  false, workers.launcher());
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  const auto scan = service.ready();
  REQUIRE(scan);
  const auto node = query::resolve(*scan->tree, items.generic_string());
  REQUIRE(node);
  const auto mark = service.add_to_set(scan->id, *node, service.status().set->revision);
  REQUIRE(mark);
#if defined(_WIN32)
  std::ifstream held;
  if (partial) {
    held.open(locked / "held.txt");
    REQUIRE(held.is_open());
  }
#else
  if (partial) fs::permissions(locked, fs::perms::none);
#endif
  workers.fail = workers.starts + 2;  // Allow the delete worker, then fail the rescan.
  const auto started = batch ? service.start_set_delete(scan->id, mark->revision, 42)
                             : service.start_delete(scan->id, *node, 42);
  service.wait_until_idle();
#if !defined(_WIN32)
  if (partial) fs::permissions(locked, fs::perms::owner_all);
#endif
  REQUIRE(started);
  CHECK(workers.starts == workers.fail);
  CHECK_FALSE(fs::exists(items / "example.txt"));
  CHECK(fs::exists(locked / "held.txt") == partial);
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  const auto check_result = [&] {
    const auto body =
        test::json(api.handle({.method = "GET",
                               .path = batch ? "/api/v1/set/delete" : "/api/v1/delete",
                               .host = "localhost:4321",
                               .token = "test"}));
    JsonFields fields(&body);
    CHECK(fields.text("state") == "failed");
    CHECK(fields.count("attempt") == 42);
    CHECK_FALSE(fields.optional("busy"));
    CHECK_FALSE(fields.boolean("rescan"));
    CHECK((fields.count("errors") > 0) == partial);
    if (!partial) CHECK(fields.text("problem").contains("after the removal"));
    JsonFields removed(fields.get("removed"));
    CHECK(removed.count("files") == 1);
    CHECK(fields.ok());
  };
  check_result();
  const auto status = test::json(api.handle(
      {.method = "GET", .path = "/api/v1/status", .host = "localhost:4321", .token = "test"}));
  JsonFields fields(&status);
  CHECK(fields.text("state") == "failed");
  CHECK_FALSE(fields.optional("scanning"));
  CHECK(fields.text("error").contains("the scan after a delete could not start"));
  CHECK(fields.count("scan_id") == scan->id);
  CHECK(fields.ok());
  const auto saved = load_delete_set(*options.set_file, root.generic_string());
  REQUIRE(saved);
  CHECK(reserve_delete_set(*options.set_file, root.generic_string(), *saved).has_value());
  REQUIRE(api.handle({.method = "POST",
                      .path = "/api/v1/rescan",
                      .host = "localhost:4321",
                      .token = "test"})
              .status == 202);
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::ready);
  CHECK_FALSE(service.status().error);
  const auto fresh = service.ready();
  REQUIRE(fresh);
  CHECK(fresh != scan);
  CHECK_FALSE(query::resolve(*fresh->tree, (items / "example.txt").generic_string()));
  CHECK(confirmation->asked().size() + confirmation->asked_sets().size() == 1);
  check_result();
}

}  // namespace
}  // namespace maior::server
