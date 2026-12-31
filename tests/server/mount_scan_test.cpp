#include "server/mount_scan.h"

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <thread>
#include <vector>

#include "api/api.h"
#include "api/set_parts.h"
#include "api/tree_body.h"
#include "query/node.h"
#include "server/agent_review.h"
#include "server/system.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/temp_dir.h"
#include "support/wait.h"
#include "tree/builder.h"
#include "util/json.h"

#if defined(__linux__)
#include "support/linux_mount.h"
#endif

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using api::MountStart;
using tree::kRoot;
using tree::NodeRef;

TEST_CASE("mount selection excludes system paths by component on the scanning system", "[mount]") {
  for (const auto* path : {"/proc", "/proc/sys", "/sys", "/dev/pts", "/run/user/5"})
    CHECK(system_mount(path, "Linux"));
  for (const auto* path : {"/mnt", "/home", "/home/me/work", "/system", "/processor", "/running"})
    CHECK_FALSE(system_mount(path, "Linux"));
  for (const auto* path :
       {"/dev", "/dev/fd", "/.vol", "/net", "/home", "/private/var/run/x", "/System/Volumes/VM",
        "/System/Volumes/Preboot", "/System/Volumes/Update", "/System/Volumes/xarts",
        "/System/Volumes/iSCPreboot", "/System/Volumes/Hardware"})
    CHECK(system_mount(path, "macOS"));
  for (const auto* path : {"/Volumes/Work", "/System/Volumes/Data", "/System/Volumes/VMware"})
    CHECK_FALSE(system_mount(path, "macOS"));
  CHECK(system_mount("C:/mount", "Windows"));
}

TEST_CASE("only a skipped folder in the current ready scan can be requested", "[mount]") {
  const ScanFunction scan = [](const std::string&, ScanProgress&, std::stop_token) {
    tree::TreeBuilder builder("/");
    builder.add_dir(kRoot, "ordinary", 10);
    builder.add_dir(kRoot, "dev");
    return ScanOutcome{.tree = std::move(builder).build(), .not_entered = {NodeRef(2)}};
  };
  const test::TempDir tmp;
  Service service(tmp.path().generic_string(), scan, nullptr);
  CHECK(service.start_mount(1, NodeRef(2)) == MountStart::not_ready);
  service.start_initial_scan();
  service.wait_until_idle();
  const auto ready = service.ready();
  REQUIRE(ready);
  CHECK(service.start_mount(ready->id + 1, NodeRef(2)) == MountStart::stale_scan);
  CHECK(service.start_mount(ready->id, NodeRef(77)) == MountStart::not_found);
  CHECK(service.start_mount(ready->id, kRoot) == MountStart::not_mount);
  CHECK(service.start_mount(ready->id, NodeRef(1)) == MountStart::not_mount);
#if defined(_WIN32)
  CHECK(service.start_mount(ready->id, NodeRef(2)) == MountStart::unsupported);
#else
  CHECK(service.start_mount(ready->id, NodeRef(2)) == MountStart::protected_mount);
#endif
  CHECK(service.ready() == ready);
  CHECK_FALSE(service.cancel_scan());
}

NodeRef at(const api::ReadyScan& scan, const fs::path& path) {
  const auto result = query::resolve(*scan.tree, path.generic_string());
  REQUIRE(result);
  return *result;
}

// Use a real temporary tree for path and ownership checks. The injected scan
// changes only which folders are reported as mounted. Every dialog declines.
struct MountReview {
  test::TempDir tmp;
  fs::path home = fs::canonical(tmp.path());
  test::TempHome guard{home};
  fs::path root = home / "tree";
  fs::path parent = root / "a/b";
  fs::path branch = parent / "branch";
  fs::path volume = branch / "mount";
  fs::path remote = volume / "file";
  fs::path local = parent / "local";
  fs::path sibling = root / "a/b-other";
  std::shared_ptr<test::FakeConfirmation> dialog =
      std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  std::optional<Service> service;
  bool expanded = false;

  explicit MountReview(bool added = true) {
    fs::create_directories(volume);
    test::write_file(local, 8192);
    test::write_file(sibling, 4096);
    auto scanner = [this, added, disk = disk_scanner(1)](
                       const std::string& path, ScanProgress& progress, std::stop_token stop) {
      auto result = disk(path, progress, stop);
      if (result && expanded) {
        const auto node = query::resolve(result->tree, volume.generic_string()).value();
        result->crossed_mounts.push_back(
            {volume.generic_string(), result->tree.allocated(node), added});
      }
      return result;
    };
    service.emplace(root.generic_string(), std::move(scanner), nullptr, nullptr,
                    DeleteOptions{.confirmation = dialog, .home = home.generic_string()},
                    EstimateSources{}, std::nullopt, std::nullopt, true);
    service->start_initial_scan();
    service->wait_until_idle();
    REQUIRE(service->ready());
  }

  void expand() {
    test::write_file(remote, 1 << 20);
    expanded = true;
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
    REQUIRE(service->ready()->crossed_mounts.size() == 1);
  }

  NodeRef node(const fs::path& path) const { return at(*service->ready(), path); }
  std::uint64_t scan() const { return service->ready()->id; }
  api::SetView view() const { return service->delete_set(false).value(); }

  JsonValue propose(const std::vector<fs::path>& paths) {
    JsonWriter writer(JsonWriter::Style::compact);
    writer.begin_object();
    writer.string("op", "set.add");
    writer.integer("scan_id", scan());
    writer.integer("revision", view().revision);
    writer.begin_array("paths");
    for (const auto& path : paths) writer.string(path.generic_string());
    writer.end_array();
    writer.end_object();
    return test::json_of(agent_review(*service, writer.text()));
  }
};

TEST_CASE("an added mount pauses a containing mark without authorizing any action on it",
          "[mount][review]") {
  MountReview env;
  auto& service = *env.service;
  REQUIRE(service.add_to_set(env.scan(), env.node(env.parent), env.view().revision));
  const auto before = env.view();
  REQUIRE(before.present == 1);
  env.expand();
  const auto ready = service.ready();
  const auto revision = before.revision;
  // A set view obtained just before the new map cannot repaint the mounted subtree either.
  CHECK(api::set_cuts(before, *ready).empty());
  for (bool check : {false, true}) {
    const auto view = service.delete_set(check).value();
    REQUIRE(view.members.size() == 1);
    const auto& member = view.members.front();
    CHECK(view.revision == revision);
    CHECK(view.present == 0);
    CHECK(view.allocated == 0);
    CHECK(view.files == 0);
    CHECK(member.entry == before.members.front().entry);
    CHECK(member.node == tree::kNoNode);
    CHECK(member.paused_node == env.node(env.parent));
    REQUIRE(member.changed);
    CHECK(member.changed->contains("mounted folder"));
    CHECK(member.allocated == 0);
    CHECK(member.files == 0);
    CHECK(api::set_cuts(view, *ready).empty());
  }
  for (const auto& path :
       {env.parent.parent_path(), env.parent, env.branch, env.volume, env.remote}) {
    const auto id = env.node(path);
    const auto body = test::json_of(api::node_body(*ready, id, service));
    CHECK_FALSE(*body.find("deletable")->boolean());
    CHECK(body.find("protected")->string()->contains("mounted"));
    const auto mark = service.add_to_set(env.scan(), id, revision);
    REQUIRE_FALSE(mark);
    CHECK(mark.error().error == api::DeleteError::protected_item);
    CHECK_FALSE(service.keep_in_set(env.scan(), id, revision));
    const auto direct = service.start_delete(env.scan(), id);
    REQUIRE_FALSE(direct);
    CHECK(direct.error().error == api::DeleteError::protected_item);
    const auto answer = env.propose({env.sibling, path});
    REQUIRE(answer.find("error"));
    CHECK(*answer.find("error")->string() == "protected");
  }
  CHECK(env.view().revision == revision);
  CHECK_FALSE(service.keep_in_set(env.scan(), env.node(env.local), revision));
  CHECK_FALSE(service.add_to_set(env.scan(), env.node(env.local), revision));
  CHECK(env.propose({env.sibling}).find("results"));
  const auto mixed = env.view();
  REQUIRE(mixed.members.size() == 2);
  CHECK(mixed.present == 1);
  CHECK(mixed.files == 1);
  CHECK(mixed.allocated == ready->tree->allocated(env.node(env.sibling)));
  const auto cuts = api::set_cuts(mixed, *ready);
  REQUIRE(cuts.size() == 1);
  CHECK(cuts.front().node == env.node(env.sibling));
  const auto refused = service.start_set_delete(env.scan(), mixed.revision);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().error == api::DeleteError::changed);
  CHECK(env.dialog->asked_sets().empty());
  CHECK(env.dialog->asked().empty());
  const auto entry = before.members.front().entry;
  REQUIRE(service.remove_from_set(removal::EntryNumbers(&entry, 1), mixed.revision));
  REQUIRE(service.add_to_set(env.scan(), env.node(env.local), env.view().revision));
  CHECK(env.view().present == 2);
  CHECK(env.view().files == 2);
  REQUIRE(service.start_set_delete(env.scan(), env.view().revision));
  service.wait_until_idle();
  REQUIRE(env.dialog->asked_sets().size() == 1);
  CHECK(env.dialog->asked_sets().front().files == 2);
  CHECK(service.set_delete_progress().state == api::DeleteState::cancelled);
  CHECK(fs::file_size(env.remote) == 1 << 20);
}

TEST_CASE("a previous exclusion covering the whole added mount remains effective",
          "[mount][review]") {
  MountReview env;
  auto& service = *env.service;
  REQUIRE(service.add_to_set(env.scan(), env.node(env.parent), env.view().revision));
  auto kept = env.volume;
  SECTION("the mount itself was excluded") {}
  SECTION("a folder above the mount was excluded") { kept = env.branch; }
  REQUIRE(service.keep_in_set(env.scan(), env.node(kept), env.view().revision));
  env.expand();
  const auto view = env.view();
  REQUIRE(view.present == 1);
  CHECK(view.files == 1);
  CHECK(view.members.front().paused_node == tree::kNoNode);
  REQUIRE(view.kept == 1);
  const auto& entry = view.members.front().kept.front();
  CHECK(entry.node == env.node(kept));
  const auto cuts = api::set_cuts(view, *service.ready());
  REQUIRE(cuts.size() == 1);
  CHECK(cuts.front().kept == std::vector<NodeRef>{env.node(kept)});
  CHECK_FALSE(service.unkeep_in_set(entry.entry, view.revision));
  CHECK_FALSE(service.start_delete(env.scan(), env.node(env.parent)));
  CHECK(env.view().revision == view.revision);
  REQUIRE(service.start_set_delete(env.scan(), view.revision));
  service.wait_until_idle();
  REQUIRE(env.dialog->asked_sets().size() == 1);
  CHECK(env.dialog->asked_sets().front().files == 1);
  CHECK(env.dialog->asked_sets().front().allocated == view.allocated);
  CHECK(service.set_delete_progress().state == api::DeleteState::cancelled);
}

TEST_CASE(
    "an existing mark on the mount is paused, while explicit --cross keeps the old parent policy",
    "[mount][review]") {
  SECTION("the mount itself was previously marked") {
    MountReview env;
    REQUIRE(env.service->add_to_set(env.scan(), env.node(env.volume), env.view().revision));
    env.expand();
    const auto view = env.view();
    CHECK(view.present == 0);
    REQUIRE(view.members.front().changed);
    CHECK(view.members.front().changed->contains("mounted volume"));
    CHECK(view.members.front().paused_node == env.node(env.volume));
    CHECK_FALSE(env.service->start_set_delete(env.scan(), view.revision));
    CHECK(env.dialog->asked_sets().empty());
  }
  SECTION("a mount selected at startup") {
    MountReview env(false);
    env.expand();
    REQUIRE(env.service->add_to_set(env.scan(), env.node(env.parent), env.view().revision));
    CHECK(env.view().present == 1);
    REQUIRE(env.service->start_delete(env.scan(), env.node(env.parent)));
    env.service->wait_until_idle();
    CHECK(env.service->delete_progress().state == api::DeleteState::cancelled);
  }
}

#if defined(__linux__)
using test::LinuxMount;

api::Response post_mount(Service& service, const api::ReadyScan& snapshot, NodeRef node) {
  const api::Api api(service, {.token = "test", .port = 4321}, {});
  return api.handle(
      {.method = "POST",
       .path = "/api/v1/scan/mount",
       .params = {{"scan", std::to_string(snapshot.id)}, {"id", std::to_string(node.value())}},
       .host = "localhost:4321",
       .token = "test"});
}

TEST_CASE("mount progress and its original tree are retired together", "[linux][mount][threads]") {
  using namespace std::chrono_literals;
  const test::TempDir tmp;
  const test::TempHome home(tmp.path());
  const auto root = fs::canonical(tmp.path()) / "root";
  const auto work = root / "work";
  test::write_file(root / "ordinary", 3);
  test::write_file(work / "data", 500);
  const LinuxMount selected(work);

  // Both scans launch the walk and then a preview worker. Stop at the second preview,
  // after the successful mount walk, while status requests can still read the service.
  std::atomic<int> starts = 0;
  std::promise<void> at_preview, release;
  auto waiting = at_preview.get_future();
  auto resume = release.get_future();
  const WorkerLauncher launch = [&](WorkerTask task) {
    if (++starts == 4) {
      at_preview.set_value();
      (void)resume.wait_for(10s);
    }
    return std::jthread(std::move(task));
  };
  Service service(root.generic_string(), disk_scanner(1), nullptr, nullptr, {}, {}, RuleSources{},
                  {}, false, launch);
  service.start_initial_scan();
  service.wait_until_idle();
  service.wait_rules_idle();
  const auto before = service.ready();
  REQUIRE(before);
  const auto id = at(*before, work);
  REQUIRE(post_mount(service, *before, id).status == 202);
  const bool reached = waiting.wait_for(5s) == std::future_status::ready;
  const auto during = service.status();
  const auto visible = service.ready();
  const bool stopped = service.cancel_scan();
  const auto rescan = service.start_rescan();
  release.set_value();
  service.wait_until_idle();
  service.wait_rules_idle();
  REQUIRE(reached);
  CHECK(during.state == api::ScanState::scanning);
  REQUIRE(during.scanning);
  REQUIRE(during.scanning->mount);
  CHECK(during.scanning->mount->node == id);
  CHECK(during.ready == before);
  CHECK(visible == before);
  CHECK_FALSE(stopped);
  CHECK(rescan == api::RescanStart::scan_running);
  const auto after = service.status();
  REQUIRE(after.state == api::ScanState::ready);
  CHECK_FALSE(after.scanning);
  REQUIRE(after.ready);
  CHECK(after.ready->id != before->id);
  CHECK(after.ready->stats.logical == 503);
  CHECK(service.rules_state()->index_for(after.ready->id));
}

TEST_CASE("a partial scan reads only the selected mount, keeps nested boundaries and pins rescans",
          "[linux][mount][threads]") {
  const test::TempDir tmp;
  const auto root = fs::canonical(tmp.path()) / "tree";
  const auto work = root / "home/me/work";
  const auto nested = work / "sub/mnt";
  const auto sibling = root / "archive";
  test::write_file(root / "outside", 11);
  test::write_file(work / "sub/data", 100);
  test::write_file(nested / "file", 200);
  test::write_file(sibling / "file", 300);
  const LinuxMount selected(work), inside(nested), other(sibling);
  std::vector<std::string> reads;
  auto disk = disk_scanner(2);
  ScanFunction scan = [&](const std::string& path, ScanProgress& progress, std::stop_token stop) {
    reads.push_back(path);
    auto result = disk(path, progress, stop);
    if (result) {
      result->errors = 1;
      result->denied = 1;
      result->read_errors.push_back({.path = path + "/issue", .listing = true, .denied = true});
    }
    return result;
  };
  const auto state = fs::canonical(tmp.path()) / "state";
  const CacheOptions cache{.file = state / "tree.shape", .key = 123};
  auto dialog = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Service service(root.generic_string(), scan, nullptr, nullptr,
                  DeleteOptions{.confirmation = dialog, .remote_confirmation = true},
                  EstimateSources{.saved_scans = state / "scans.json"}, {}, cache);
  service.start_initial_scan();
  service.wait_until_idle();
  const auto first = service.ready();
  REQUIRE(first);
  CHECK(first->tree->logical(kRoot) == 11);
  REQUIRE(first->not_entered.size() == 2);
  const auto mark = at(*first, work);
  REQUIRE(first->is_not_entered(mark));
  const auto parent = work.parent_path();
  const auto marked =
      service.add_to_set(first->id, at(*first, parent), service.status().set->revision);
  REQUIRE(marked);
  const auto check_paused = [&](const api::ReadyScan& current) {
    const auto view = service.delete_set(false).value();
    REQUIRE(view.members.size() == 1);
    CHECK(view.revision == marked->revision);
    CHECK(view.members.front().paused_node == at(current, parent));
    CHECK(view.present == 0);
    CHECK(view.allocated == 0);
    CHECK(api::set_cuts(view, current).empty());
    CHECK_FALSE(service.start_set_delete(current.id, view.revision));
    CHECK(dialog->asked_sets().empty());
  };
  const auto saved = test::read_text(cache.file);
  const auto estimate = test::read_text(state / "scans.json");
  REQUIRE_FALSE(saved.empty());
  REQUIRE_FALSE(estimate.empty());
  // An unrelated change is not read until the next full rescan.
  test::write_file(root / "outside", 17);
  REQUIRE(post_mount(service, *first, mark).status == 202);
  service.wait_until_idle();
  const auto second = service.ready();
  REQUIRE(second);
  INFO(service.status().error.value_or(""));
  REQUIRE(second->id != first->id);
  check_paused(*second);
  CHECK(reads == std::vector<std::string>{root.generic_string(), work.generic_string()});
  CHECK(second->tree->name(kRoot) == root.generic_string());
  CHECK(second->stats.logical == 111);
  CHECK(second->stats.files == 2);
  CHECK(second->stats.errors == 2);
  CHECK(second->stats.denied == 2);
  REQUIRE(second->read_errors.size() == 2);
  CHECK(second->is_not_entered(at(*second, nested)));
  CHECK(second->is_not_entered(at(*second, sibling)));
  CHECK_FALSE(second->is_not_entered(at(*second, work)));
  CHECK(first->tree->logical(kRoot) == 11);
  CHECK(test::error_code(post_mount(service, *first, mark)) == "stale_scan");
  CHECK(test::error_code(post_mount(service, *second, at(*second, work))) == "not_mount");
  REQUIRE(second->crossed_mounts.size() == 1);
  CHECK(second->crossed_mounts.front().path == work.generic_string());
  CHECK(second->crossed_mounts.front().allocated == second->tree->allocated(at(*second, work)));
  const auto file = at(*second, work / "sub/data");
  const auto direct = service.start_delete(second->id, file);
  REQUIRE_FALSE(direct);
  CHECK(direct.error().error == api::DeleteError::protected_item);
  CHECK(dialog->asked().empty());
  REQUIRE(post_mount(service, *second, at(*second, nested)).status == 202);
  service.wait_until_idle();
  const auto third = service.ready();
  REQUIRE(third);
  REQUIRE(third->id != second->id);
  check_paused(*third);
  CHECK(third->stats.logical == 311);
  CHECK(third->stats.files == 3);
  REQUIRE(third->not_entered.size() == 1);
  CHECK(third->is_not_entered(at(*third, sibling)));
  REQUIRE(third->crossed_mounts.size() == 2);
  for (const auto& entered : third->crossed_mounts)
    CHECK(entered.allocated == third->tree->allocated(at(*third, entered.path)));
  CHECK(reads.back() == nested.generic_string());
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  const auto full = service.ready();
  REQUIRE(full);
  REQUIRE(full->id != third->id);
  check_paused(*full);
  CHECK(reads.back() == root.generic_string());
  CHECK(full->stats.logical == 317);
  CHECK(full->crossed_mounts.size() == 2);
  CHECK(full->is_not_entered(at(*full, sibling)));
  CHECK(test::read_text(cache.file) == saved);
  CHECK(test::read_text(state / "scans.json") == estimate);
  CHECK_FALSE(service.status().last_scan_saved);

  // The inode, mount ids and last name do not change when the parent moves.
  fs::rename(root / "home/me", root / "home/moved");
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  service.wait_until_idle();
  const auto moved = service.ready();
  REQUIRE(moved->id != full->id);
  CHECK(moved->is_not_entered(at(*moved, root / "home/moved/work")));
  CHECK(moved->crossed_mounts.empty());
  CHECK(moved->stats.logical == 17);
}

TEST_CASE("a failed or cancelled mount scan leaves the previous map navigable",
          "[linux][mount][threads]") {
  const test::TempDir tmp;
  const auto root = fs::canonical(tmp.path()) / "base";
  const auto work = root / "parent/work";
  test::write_file(root / "keep", 11);
  test::write_file(work / "data", 100);
  test::write_file(tmp.path() / "elsewhere/secret", 200);
  std::optional<LinuxMount> selected(work);
  auto disk = disk_scanner(2);
  bool fail = false, replace = false, hold = false;
  std::atomic<bool> entered = false;
  ScanFunction scan = [&](const std::string& path, ScanProgress& progress,
                          std::stop_token stop) -> std::expected<ScanOutcome, std::string> {
    if (path != root.generic_string()) {
      entered = true;
      if (fail) return std::unexpected("cannot read mounted root");
      if (replace) {
        fs::rename(work, root / "old");
        fs::create_directory_symlink(tmp.path() / "elsewhere", work);
      }
      while (hold && !stop.stop_requested())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return disk(path, progress, stop);
  };
  Service service(root.generic_string(), scan, nullptr);
  service.start_initial_scan();
  service.wait_until_idle();
  const auto first = service.ready();
  REQUIRE(first);
  const auto target = at(*first, work);
  REQUIRE(first->is_not_entered(target));
  bool cancel = false;
  SECTION("the mount goes away") { selected.reset(); }
  SECTION("a parent is replaced by a symlink") {
    fs::rename(root / "parent", root / "old");
    fs::create_directory_symlink(root / "old", root / "parent");
  }
  SECTION("the target is replaced by another mount before the scan") {
    fs::rename(work, root / "old");
    test::write_file(work / "different", 333);
    selected.emplace(work);
  }
  SECTION("the target is replaced after opening") { replace = true; }
  SECTION("the mounted root cannot be read") { fail = true; }
  SECTION("cancel a partial scan") { hold = cancel = true; }
  REQUIRE(post_mount(service, *first, target).status == 202);
  if (cancel) {
    REQUIRE(test::wait_until([&] { return entered.load(); }));
    const auto status = service.status();
    REQUIRE(status.scanning);
    REQUIRE(status.scanning->mount);
    CHECK(status.scanning->mount->node == target);
    CHECK(status.scanning->mount->path == work.generic_string());
    CHECK_FALSE(status.scanning->map);
    CHECK(status.ready == first);
    CHECK(service.start_mount(first->id, target) == MountStart::scan_running);
    CHECK(service.start_rescan() == api::RescanStart::scan_running);
    REQUIRE(service.cancel_scan());
  }
  service.wait_until_idle();
  CHECK(service.ready() == first);
  CHECK(service.ready()->is_not_entered(target));
  CHECK(service.ready()->stats.logical == 11);
  CHECK(service.status().cancelled == cancel);
  if (cancel) {
    CHECK(service.status().state == api::ScanState::ready);
    CHECK_FALSE(service.status().error);
  } else {
    CHECK(service.status().state == api::ScanState::failed);
    REQUIRE(service.status().error);
  }
  if (!replace && !fail && !cancel) CHECK_FALSE(entered.load());
}
#endif

}  // namespace
}  // namespace maior::server
