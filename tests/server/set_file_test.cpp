#include "server/set_file.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <format>
#include <future>
#include <string>
#include <vector>

#include "removal/target.h"
#include "scan/os.h"
#include "server/rule_files.h"
#include "server/state_file.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

constexpr auto kPrivateFile = fs::perms::owner_read | fs::perms::owner_write;

const std::vector<SavedMember> kSet{{.path = "/r/a", .kept = {"/r/a/k", "/r/a/x/y"}},
                                    {.path = "/r/b"}};

TEST_CASE("a saved review binds the full identity and both accounts to the reserved version") {
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  auto items = kSet;
  // Both numbers exceed the precision of a JSON double. The serial has its high bit set.
  items.front().drive_review = os::DriveReview{.identity = {-31, 0xfeed'1234'5678'9abcULL},
                                               .creation_ticks = 133'123'456'789'012'345,
                                               .account_sid = "S-1-5-21-1-2-3-101",
                                               .owner_sid = "S-1-5-32-544"};
  const auto saved = save_delete_set(file, "/r", items).value();
  REQUIRE(save_delete_set(file, "/s", {{.path = "/s/other"}}));
  CHECK(load_delete_set(file, "/r").value() == saved);
  auto stale = saved;
  auto& member = stale.members.front();
  SECTION("device") { ++member.drive_review->identity.dev; }
  SECTION("directory") { ++member.drive_review->identity.file_id; }
  SECTION("reused file ID") { ++member.drive_review->creation_ticks; }
  SECTION("requesting account") { member.drive_review->account_sid += "-4"; }
  SECTION("folder owner") { member.drive_review->owner_sid = "S-1-5-21-1-2-3-1002"; }
  SECTION("ordinary instead of reviewed") { member.drive_review.reset(); }
  SECTION("same bytes under another path") { member.path = "/r/renamed"; }
  const auto reservation = reserve_delete_set(file, "/r", stale);
  REQUIRE_FALSE(reservation);
  CHECK(reservation.error().error == api::DeleteError::stale_revision);
  const auto edit = save_delete_set(file, "/r", {}, stale);
  REQUIRE_FALSE(edit);
  CHECK(edit.error().error == api::DeleteError::stale_revision);
  CHECK(load_delete_set(file, "/r").value() == saved);
  CHECK(reserve_delete_set(file, "/r", saved));
}

TEST_CASE("a saved set comes back, in a private file and directory") {
  const test::TempDir t;
  const fs::path file = t.path() / "state/maior/delete-set.json";
  CHECK(load_delete_set(file, "/r").value().members.empty());
  REQUIRE(save_delete_set(file, "/r", kSet));
  CHECK(test::has_mode(file, kPrivateFile));
  CHECK(test::has_mode(t.path() / "state/maior", fs::perms::owner_all));
  CHECK(load_delete_set(file, "/r").value().members == kSet);
  CHECK(load_delete_set(file, "/other").value().members.empty());
}

TEST_CASE("each root has its own set, even after clearing it") {
  const test::TempDir t;
  const fs::path file = t.path() / "delete-set.json";
  const std::vector<SavedMember> other{{.path = "/s/c"}};
  REQUIRE(save_delete_set(file, "/r", kSet));
  REQUIRE(save_delete_set(file, "/s", other));
  CHECK(load_delete_set(file, "/r").value().members == kSet);
  CHECK(load_delete_set(file, "/s").value().members == other);
  const auto before = load_delete_set(file, "/r").value();
  REQUIRE(save_delete_set(file, "/r", {}, before));
  CHECK(load_delete_set(file, "/r").value().members.empty());
  CHECK(load_delete_set(file, "/s").value().members == other);
}

TEST_CASE("the file keeps the sets of 50 roots") {
  const test::TempDir t;
  const fs::path file = t.path() / "delete-set.json";
  for (int i = 0; i < 50; ++i) {
    const std::string root = std::format("/r{}", i);
    REQUIRE(save_delete_set(file, root, {{.path = root + "/a"}}));
  }
  const auto full = save_delete_set(file, "/one-more", {{.path = "/one-more/a"}});
  REQUIRE_FALSE(full);
  CHECK(full.error().error == api::DeleteError::set_full);
  CHECK(load_delete_set(file, "/r0").value().members.size() == 1);
  CHECK(load_delete_set(file, "/r49").value().members.size() == 1);
  CHECK(load_delete_set(file, "/one-more").value().members.empty());
}

TEST_CASE("simultaneous set writers in two processes preserve both roots or reject a stale edit",
          "[threads][mark-lock]") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  std::array<std::string, 2> roots{"/r", "/s"};
  SECTION("different roots") {}
  SECTION("the same root") { roots[1] = roots[0]; }
  std::array<os::Child, 2> children;
  for (std::size_t i = 0; i < children.size(); ++i) {
    const std::vector<std::string> argv{SET_WRITER, t.path().string(), roots[i]};
    auto child = os::spawn(argv, os::Output::capture, os::Output::discard, os::Input::pipe);
    REQUIRE(child);
    children[i] = std::move(*child);
  }
  for (auto& child : children) {
    char ready{};
    REQUIRE(os::read_some(child.output, std::span(&ready, 1)) == 1);
    REQUIRE(ready == '!');
  }
  for (auto& child : children) REQUIRE(os::write_all(child.input, "g"));
  std::vector<int> codes;
  for (auto& child : children) codes.push_back(os::wait_child(child.pid).value().code.value());
  std::ranges::sort(codes);
  CHECK(codes == std::vector<int>{0, roots[0] == roots[1] ? 5 : 0});
  for (const auto& root : roots) {
    CHECK(load_delete_set(file, root).value().members ==
          std::vector<SavedMember>{{.path = root + "/a", .kept = {root + "/a/k"}}});
  }
}

TEST_CASE("a waiting edit checks the generation published by the other writer",
          "[threads][mark-lock]") {
  using namespace std::chrono_literals;
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  const auto other = temp.path() / "next.json";
  const auto newer = save_delete_set(other, "/r", kSet).value();
  const auto bytes = test::read_text(other);
  auto blocked = lock_state_file(file).value();
  auto waiting = std::async(std::launch::async,
                            [&] { return save_delete_set(file, "/r", {{.path = "/r/local"}}); });
  const auto pending = waiting.wait_for(50ms);
  const auto published = write_state_file(file, bytes);
  blocked = Fd{};
  const auto result = waiting.get();
  REQUIRE(published);
  CHECK(pending == std::future_status::timeout);
  REQUIRE_FALSE(result);
  CHECK(result.error().error == api::DeleteError::stale_revision);
  CHECK(load_delete_set(file, "/r").value() == newer);
  REQUIRE(save_delete_set(file, "/r", {{.path = "/r/local"}}, newer));
}

TEST_CASE("a stalled file writer cannot hold a reservation indefinitely", "[threads][mark-lock]") {
  using namespace std::chrono_literals;
  const test::TempDir temp;
  const auto file = temp.path() / "delete-set.json";
  const auto before = save_delete_set(file, "/r", kSet).value();
  auto blocked = lock_state_file(file).value();
  auto pending =
      std::async(std::launch::async, [&] { return reserve_delete_set(file, "/r", before); });
  const auto status = pending.wait_for(3s);
  blocked = Fd{};
  const auto reservation = pending.get();
  CHECK(status == std::future_status::ready);
  REQUIRE_FALSE(reservation);
  CHECK(reservation.error().error == api::DeleteError::set_unavailable);
  CHECK(load_delete_set(file, "/r").value() == before);

  // Another window saved the same members. Even this generation change matters on retry.
  const auto newer = save_delete_set(file, "/r", kSet, before).value();
  REQUIRE(newer.generation > before.generation);
  const auto stale = save_delete_set(file, "/r", {}, before);
  REQUIRE_FALSE(stale);
  CHECK(stale.error().error == api::DeleteError::stale_revision);
  CHECK(load_delete_set(file, "/r").value() == newer);
  REQUIRE(reserve_delete_set(file, "/r", newer));
}

TEST_CASE("a process exits with the set file lock and an incomplete replacement", "[mark-lock]") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  REQUIRE(save_delete_set(file, "/r", kSet));
  const std::vector<std::string> argv{SET_WRITER, t.path().string(), "interrupt"};
  const auto stopped = os::run_command(argv, os::Output::discard);
  REQUIRE(stopped);
  REQUIRE(stopped->status.code == 0);
  CHECK(load_delete_set(file, "/r").value().members == kSet);
  REQUIRE(save_delete_set(file, "/s", {{.path = "/s/item"}}));
  CHECK(load_delete_set(file, "/r").value().members == kSet);
}

TEST_CASE("a legacy set file keeps its exclusions and an empty set keeps its generation") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  REQUIRE(os::write_new_file(
      file,
      R"({"format":1,"sets":[{"root":"/r","members":[{"path":"/r/a","kept":["/r/a/k","/r/a/x/y"]}]}]})",
      0600));
  const auto before = load_delete_set(file, "/r").value();
  REQUIRE(before.members == std::vector<SavedMember>{kSet[0]});
  const auto empty = save_delete_set(file, "/r", {}, before);
  REQUIRE(empty);
  CHECK(empty->generation > before.generation);
  CHECK(load_delete_set(file, "/r").value() == *empty);
  CHECK(save_delete_set(file, "/r", kSet).error().error == api::DeleteError::stale_revision);
}

TEST_CASE("the set lock never follows a link", "[posix]") {
  const test::TempDir t;
  const auto file = t.path() / "delete-set.json";
  const auto target = t.path() / "elsewhere";
  REQUIRE(os::write_new_file(target, "untouched", 0600));
  fs::create_symlink(target, t.path() / "delete-set.json.lock");
  CHECK_FALSE(save_delete_set(file, "/r", kSet));
  CHECK(test::read_text(target) == "untouched");
}

TEST_CASE("a path that is not UTF-8 comes back byte for byte") {
  const test::TempDir t;
  const fs::path file = t.path() / "delete-set.json";
  const std::string odd = "/r/caf\xe9/\xff\x01";
  const std::vector<SavedMember> set{{.path = odd, .kept = {odd + "/k\x80"}}};
  REQUIRE(save_delete_set(file, "/r", set));
  CHECK(load_delete_set(file, "/r").value().members == set);
  CHECK(test::read_text(file).find("hex:") != std::string::npos);
}

TEST_CASE("places outside the root come back as the file has them") {
  const test::TempDir t;
  const fs::path file = t.path() / "delete-set.json";
  const std::vector<SavedMember> set{{.path = "/r"}, {.path = "/rx/a"}, {.path = "/r/a"}};
  REQUIRE(save_delete_set(file, "/r", set));
  CHECK(load_delete_set(file, "/r").value().members == set);
}

TEST_CASE("an unreadable set file cannot be replaced by an edit") {
  const test::TempDir t;
  const fs::path file = t.path() / "delete-set.json";
  for (const std::string text :
       {"", "{", "[]", R"({"format":2,"sets":[]})", R"({"format":1})",
        R"({"format":1,"sets":[{"root":"/r","members":[{"path":"/r/a"}]}]})",
        R"({"format":1,"sets":[{"root":"r","members":[]}]})",
        R"({"format":1,"sets":[{"root":"/r","members":[],"generation":null}]})",
        R"({"format":1,"sets":[{"root":"/r","members":[]},{"root":"/r","members":[]}]})",
        R"({"format":1,"sets":[{"root":"/r","members":[{"path":"/r/a","kind":1,"kept":[]}]}]})",
        R"({"format":1,"sets":[{"root":"/r","members":[{"path":"/r/a","kept":[1]}]}]})",
        R"({"format":1,"sets":[{"root":"/r","members":[{"path":"hex:2f7","kept":[]}]}]})"}) {
    test::write_text(file, text);
    fs::permissions(file, kPrivateFile);
    const auto loaded = load_delete_set(file, "/r");
    REQUIRE_FALSE(loaded);
    CHECK(loaded.error().error == api::DeleteError::set_unavailable);
    CHECK_FALSE(save_delete_set(file, "/r", kSet));
    CHECK(test::read_text(file) == text);
  }
}

TEST_CASE("a set file open to other users, or a link, is not trusted", "[posix]") {
  const test::TempDir t;
  const fs::path file = t.path() / "delete-set.json";
  REQUIRE(save_delete_set(file, "/r", kSet));
  fs::permissions(file, kPrivateFile | fs::perms::others_read);
  CHECK_FALSE(load_delete_set(file, "/r"));
  CHECK_FALSE(save_delete_set(file, "/other", {}));
  CHECK(test::has_mode(file, kPrivateFile | fs::perms::others_read));
  fs::permissions(file, kPrivateFile);
  REQUIRE(load_delete_set(file, "/r").value().members == kSet);
  const fs::path target = t.path() / "elsewhere.json";
  fs::rename(file, target);
  const std::string before = test::read_text(target);
  fs::create_symlink(target, file);
  CHECK_FALSE(load_delete_set(file, "/r"));
  CHECK_FALSE(save_delete_set(file, "/r", {{.path = "/r/c"}}));
  CHECK(fs::is_symlink(fs::symlink_status(file)));
  CHECK(test::read_text(target) == before);
}

TEST_CASE("rules, state files and the delete options share one home folder") {
  const test::TempDir h;
  const std::string temp = fs::canonical(h.path()).generic_string();
  {
    const test::TempHome home(temp);
    REQUIRE(home_folder() == temp);
    CHECK(default_delete_set_file()->generic_string() ==
          temp + "/.local/state/maior/delete-set.json");
    CHECK(default_rule_paths()->home == temp);
    CHECK(default_rule_paths()->rules_dir.generic_string() == temp + "/.config/maior/rules");
  }
  {
    // A relative or odd $HOME is not a home: the user database decides.
    const test::TempHome home("relative/home");
    CHECK(home_folder() == os::home_directory());
  }
  {
    const test::TempHome home(temp + "/../x");
    CHECK(home_folder() == os::home_directory());
  }
#if defined(_WIN32)
  {
    // Git Bash gives "/c/Users/x": Windows reads it as a folder of the current drive.
    const test::TempHome home("/c/Users/x");
    CHECK(home_folder() == os::home_directory());
  }
#endif
}

TEST_CASE("the home folder of the user database stays protected whatever $HOME says") {
  const test::TempDir h;
  const test::TempHome home(fs::canonical(h.path()).generic_string());
  const auto user = os::home_directory();
  REQUIRE(user);
  const auto ids = removal::protected_identities(
      removal::Places{.root = fs::canonical(h.path()).generic_string(), .home = *home_folder()});
  CHECK(std::ranges::contains(ids, *os::identity_of(*user)));
}

TEST_CASE("the default set file is in the state directory of the home") {
  const auto file = default_delete_set_file();
  REQUIRE(file);
  CHECK(file->filename() == "delete-set.json");
  CHECK(file->parent_path().generic_string().ends_with("/.local/state/maior"));
}

}  // namespace
}  // namespace maior::server
