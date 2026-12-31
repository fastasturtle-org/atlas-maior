#include "support/linux_mount.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "api/tree_body.h"
#include "query/node.h"
#include "server/system.h"
#include "support/delete_fakes.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/scanned_item.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using test::LinuxMount;
using Kind = LinuxMount::Kind;

struct MountTree {
  test::TempDir temp;
  fs::path root = fs::canonical(temp.path()) / "root";
  std::shared_ptr<test::FakeConfirmation> confirmation =
      std::make_shared<test::FakeConfirmation>(removal::Answer::remove);
  std::optional<Service> service;

  MountTree() {
    test::write_text(root / "outer/mnt/sub/file", "mounted");
    test::write_text(root / "outer/ordinary", "ordinary");
  }

  void scan(bool cross = false) {
    std::vector<std::string> paths;
    if (cross) paths.emplace_back("outer/mnt");
    service.emplace(root.generic_string(), disk_scanner(2, paths), nullptr, nullptr,
                    DeleteOptions{.confirmation = confirmation,
                                  .home = (temp.path() / "home").generic_string(),
                                  .set_file = temp.path() / "state/delete-set.json",
                                  .remote_confirmation = true});
    REQUIRE(service->start_rescan() == api::RescanStart::started);
    service->wait_until_idle();
    REQUIRE(service->ready());
  }

  tree::NodeRef node(const std::string& path) const {
    const auto node = query::resolve(*service->ready()->tree, (root / path).generic_string());
    REQUIRE(node);
    return *node;
  }

  std::uint64_t id() const { return service->ready()->id; }
  std::uint64_t revision() const { return service->status().set->revision; }

  void act(const std::string& path, bool set) {
    if (set) {
      REQUIRE(service->add_to_set(id(), node(path), revision()));
      REQUIRE(service->start_set_delete(id(), revision()));
    } else {
      REQUIRE(service->start_delete(id(), node(path)));
    }
    service->wait_until_idle();
    CHECK(confirmation->asked().size() == (set ? 0 : 1));
    CHECK(confirmation->asked_sets().size() == (set ? 1 : 0));
  }
};

TEST_CASE("a remote mount and its descendants are refused before either question", "[linux]") {
  const auto kind = GENERATE(Kind::bind, Kind::other_device);
  const bool cross = GENERATE(false, true);
  const std::string path = GENERATE("outer/mnt", "outer/mnt/sub", "outer/mnt/sub/file");
  CAPTURE(cross, path);
  MountTree env;
  const LinuxMount selected(env.root);
  env.scan();
  REQUIRE(env.service->add_to_set(env.id(), env.node(path), env.revision()));

  // Reload the saved mark with the boundary now present, with and without --cross.
  const LinuxMount nested(env.root / "outer/mnt", kind);
  env.scan(cross);
  auto& service = *env.service;
  CHECK(service.ready()->is_not_entered(env.node("outer/mnt")) == !cross);
  const auto reviewed = service.start_set_delete(env.id(), env.revision());
  REQUIRE_FALSE(reviewed);
  if (cross || path == "outer/mnt") {
    CHECK(reviewed.error().error == api::DeleteError::protected_item);
    const auto direct = service.start_delete(env.id(), env.node(path));
    REQUIRE_FALSE(direct);
    CHECK(direct.error().error == api::DeleteError::protected_item);
    CHECK(direct.error().message.contains("outer/mnt"));
    REQUIRE(service.clear_set(env.revision()));
    const auto mark = service.add_to_set(env.id(), env.node(path), env.revision());
    REQUIRE_FALSE(mark);
    CHECK(mark.error().error == api::DeleteError::protected_item);
  } else {
    CHECK_FALSE(query::resolve(*service.ready()->tree, (env.root / path).generic_string()));
    CHECK(reviewed.error().error == api::DeleteError::set_empty);
  }
  CHECK(env.confirmation->asked().empty());
  CHECK(env.confirmation->asked_sets().empty());
  CHECK(test::read_text(env.root / "outer/mnt/sub/file") == "mounted");
}

TEST_CASE("the map keeps an entered mount readable but disables removal below it", "[linux]") {
  MountTree env;
  test::write_text(env.root / "outer/mnt-copy", "ordinary sibling");
  const LinuxMount nested(env.root / "outer/mnt");
  env.scan(true);
  const auto check = [&] {
    const auto scan = env.service->ready();
    const auto node = [&](const std::string& path) {
      const auto info = query::node_info(*scan->tree, env.node(path));
      REQUIRE(info);
      return test::json_of(api::node_body(*scan, *info, *env.service));
    };
    for (const auto* path : {"outer/mnt", "outer/mnt/sub", "outer/mnt/sub/file"}) {
      const auto item = node(path);
      CHECK_FALSE(*item.find("deletable")->boolean());
      CHECK(item.find("protected")->string()->contains("mounted"));
      CHECK_FALSE(item.find("not_entered"));
    }
    CHECK(*node("outer/mnt-copy").find("deletable")->boolean());
    const auto sub = env.node("outer/mnt/sub");
    const auto page = query::children_page(*scan->tree, sub, 0, 10);
    REQUIRE(page);
    const auto body = test::json_of(api::children_body(*scan, sub, *page, *env.service));
    const auto& items = *body.find("items")->array();
    REQUIRE(items.size() == 1);
    CHECK_FALSE(*items.front().find("deletable")->boolean());
    CHECK(items.front().find("protected")->string()->contains("mounted"));
  };
  check();
  env.act("outer/ordinary", false);
  check();
}

TEST_CASE("removing a parent on a mounted scan root leaves nested mounts alone", "[linux]") {
  const auto kind = GENERATE(Kind::bind, Kind::other_device);
  const bool cross = GENERATE(false, true);
  const bool set = GENERATE(false, true);
  CAPTURE(cross, set);
  MountTree env;
  const LinuxMount selected(env.root);
  const LinuxMount nested(env.root / "outer/mnt", kind);
  env.scan(cross);
  env.act("outer", set);
  if (set) {
    const auto progress = env.service->set_delete_progress();
    CHECK(progress.state == api::DeleteState::failed);
    CHECK(progress.errors == 1);
    REQUIRE(progress.members.size() == 1);
    CHECK(progress.members[0].removed_files == 1);
  } else {
    const auto progress = env.service->delete_progress();
    CHECK(progress.state == api::DeleteState::failed);
    CHECK(progress.errors == 1);
    CHECK(progress.removed_files == 1);
  }
  CHECK_FALSE(fs::exists(env.root / "outer/ordinary"));
  CHECK(test::read_text(env.root / "outer/mnt/sub/file") == "mounted");
}

TEST_CASE("a bind mount appearing during either question stops removal", "[linux]") {
  const bool set = GENERATE(false, true);
  const std::string path = GENERATE("outer/mnt", "outer/mnt/sub/file");
  CAPTURE(set, path);
  MountTree env;
  env.scan();
  std::optional<LinuxMount> nested;
  env.confirmation->before_answer([&] { nested.emplace(env.root / "outer/mnt"); });
  env.act(path, set);
  if (set) {
    const auto progress = env.service->set_delete_progress();
    REQUIRE(progress.members.size() == 1);
    CHECK(progress.members[0].state == api::MemberState::skipped);
    CHECK(progress.members[0].removed_files == 0);
    REQUIRE(progress.members[0].reason);
    CHECK(progress.members[0].reason->contains("mount point"));
  } else {
    const auto progress = env.service->delete_progress();
    CHECK(progress.state == api::DeleteState::failed);
    CHECK(progress.removed_files == 0);
    REQUIRE(progress.problem);
    CHECK(progress.problem->contains("mount point"));
  }
  CHECK(test::read_text(env.root / "outer/mnt/sub/file") == "mounted");
}

TEST_CASE("a directory mounted after listing is checked again on its open descriptor", "[linux]") {
  MountTree env;
  const auto target = removal::open_target(test::item_of(env.root, {"outer"}), {});
  REQUIRE(target);
  std::optional<LinuxMount> nested;
  removal::RemoveCounters counters;
  const auto report = removal::remove_target(*target, counters,
                                             [&](std::string_view name) {
                                               if (name == "mnt")
                                                 nested.emplace(env.root / "outer/mnt");
                                             },
                                             {});
  CHECK(report.errors == 1);
  CHECK(counters.files.load() == 1);
  CHECK_FALSE(fs::exists(env.root / "outer/ordinary"));
  CHECK(test::read_text(env.root / "outer/mnt/sub/file") == "mounted");
}

TEST_CASE("a mounted file is protected on its own and inside its parent", "[linux]") {
  const bool set = GENERATE(false, true);
  MountTree env;
  const LinuxMount file(env.root / "outer/mnt/sub/file");
  env.scan();
  const auto node = env.node("outer/mnt/sub/file");
  const auto direct = env.service->start_delete(env.id(), node);
  REQUIRE_FALSE(direct);
  CHECK(direct.error().error == api::DeleteError::protected_item);
  const auto mark = env.service->add_to_set(env.id(), node, env.revision());
  REQUIRE_FALSE(mark);
  CHECK(mark.error().error == api::DeleteError::protected_item);
  env.act("outer", set);
  CHECK_FALSE(fs::exists(env.root / "outer/ordinary"));
  CHECK(test::read_text(env.root / "outer/mnt/sub/file") == "mounted");
}

TEST_CASE("replacing an ancestor during confirmation leaves the original contents alone",
          "[linux]") {
  MountTree env;
  env.scan();
  env.confirmation->before_answer([&] {
    fs::rename(env.root / "outer", env.root / "previous");
    fs::create_directory(env.root / "outer");
    fs::rename(env.root / "previous/mnt", env.root / "outer/mnt");
  });
  env.act("outer/mnt/sub/file", false);
  CHECK(env.service->delete_progress().state == api::DeleteState::failed);
  CHECK(test::read_text(env.root / "outer/mnt/sub/file") == "mounted");
}

TEST_CASE("missing mount-root flags require matching mount IDs for removal", "[linux]") {
  const auto kind = GENERATE(Kind::same_id, Kind::other_id, Kind::unknown);
  MountTree env;
  const auto item = test::item_of(env.root, {"outer", "mnt", "sub", "file"});
  const LinuxMount nested(env.root / "outer/mnt", kind);
  const auto checked = removal::open_target(item, {});
  if (kind == Kind::same_id) {
    CHECK(checked);
  } else {
    REQUIRE_FALSE(checked);
    CHECK(checked.error().error == removal::CheckError::protected_item);
    CHECK(
        checked.error().message.contains(kind == Kind::unknown ? "cannot verify" : "mount point"));
  }
}

}  // namespace
}  // namespace maior::server
