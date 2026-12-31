#include <httplib.h>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include "cli/review_command.h"
#include "cli/session.h"
#include "scan/os.h"
#include "server/map_server.h"
#include "server/system.h"
#include "support/files.h"
#include "support/mark_commit.h"
#include "support/temp_dir.h"
#include "support/wait.h"
#include "util/json.h"
#include "util/json_value.h"

namespace maior::cli {
namespace {

namespace fs = std::filesystem;

struct Fixture {
  test::TempDir home;
  test::TempHome temporary{home.path()};
  test::TempDir data;
  std::string root = fs::canonical(data.path()).generic_string();

  Fixture() {
    test::require_test_home();
    test::write_file(data.path() / "a folder/日本.txt", 30);
  }

  Session mock_session() const {
    return {.tree = session_tree(root),
            .root = root,
            .state = "ready",
            .scan = 7,
            .revision = 5,
            .review = true,
            .pid = os::process_id(),
            .started = os::local_start_time(),
            .instance = std::string(32, 'a')};
  }
};

JsonValue command(std::vector<std::string> args, int expected = 0) {
  test::require_test_home();
  args.insert(args.begin(), MAIOR_BINARY);
  auto reply = os::run_command(args, os::Output::discard);
  REQUIRE(reply);
  REQUIRE(reply->status.code == expected);
  CHECK_FALSE(reply->text.contains("token"));
  CHECK_FALSE(reply->text.contains("http://"));
  CHECK_FALSE(reply->text.contains("instance"));
  const auto json = parse_json(reply->text);
  REQUIRE(json);
  return *json;
}

struct Helper {
  os::Child child;
  int port = 0;
  std::string token;

  explicit Helper(const std::string& path, std::vector<std::string> flags = {"--desktop"}) {
    test::require_test_home();
    std::vector<std::string> argv{MAIOR_BINARY, "serve", "--no-open"};
    argv.insert(argv.end(), flags.begin(), flags.end());
    argv.insert(argv.end(), {"--", path});
    auto started = os::spawn(argv, os::Output::capture, os::Output::discard, os::Input::pipe);
    REQUIRE(started);
    child = std::move(*started);
  }

  ~Helper() {
    if (child.pid > 0) {
      child.input = Fd();
      (void)os::terminate(child.pid);
      (void)os::wait_child(child.pid);
    }
  }

  void close() {
    child.input = Fd();
    const auto status = os::wait_child(child.pid);
    child.pid = 0;
    REQUIRE(status);
    CHECK(status->code == 0);
  }

  std::string line() {
    std::string text;
    char c = 0;
    while (text.size() < 64 * 1024) {
      const auto count = os::read_some(child.output, std::span(&c, 1));
      if (!count || !*count || c == '\n') break;
      text += c;
    }
    return text;
  }

  std::string event() {
    const auto json = parse_json(line());
    REQUIRE(json);
    JsonFields fields(&*json);
    const auto name = fields.text("event");
    if (name == "ready") {
      const auto url = fields.text("url");
      CHECK(url.starts_with("http://127.0.0.1:"));
      CHECK(url.contains("/#token="));
      CHECK_FALSE(url.contains('?'));
      port = std::stoi(url.substr(url.find(':', 5) + 1));
      token = url.substr(url.find("token=") + 6);
    } else {
      CHECK_FALSE(fields.optional("url"));
    }
    REQUIRE(fields.ok());
    return name;
  }
};

TEST_CASE("set add accepts 1000 paths and rejects 1001 before session lookup",
          "[proposal-limits]") {
  const Fixture f;
  std::vector<std::string> args{"set", "add", "--json", "--"};
  args.insert(args.end(), 1000, "x");
  const auto accepted = command(args, 3);
  CHECK(JsonFields(&accepted).text("error") == "no_session");
  args.emplace_back("y");
  const auto rejected = command(args, 2);
  CHECK(JsonFields(&rejected).text("error") == "usage");
}

TEST_CASE("the CLI limits set add JSON before adding the session prefix", "[proposal-limits]") {
  const Fixture f;
  const Session session = f.mock_session();
  auto port = os::bind_local(session_space(), session.tree);
  REQUIRE(port);
  constexpr std::string_view empty = R"({"op":"set.add","scan_id":7,"revision":5,"paths":[""]})";
  std::vector<std::string> paths{session.root + "/"};
  paths.front().resize(1'000'000 - empty.size(), 'x');
  JsonWriter path;
  path.string(paths.front());
  const auto answer =
      R"({"scan_id":7,"revision":6,"results":[{"path":)" + path.text() + R"(,"result":"added"}]})";
  std::vector<std::size_t> received;
  {
    std::jthread listener([&](std::stop_token stop) {
      os::listen_local(port->endpoint, stop, [&](std::string_view request) {
        received.push_back(request.size());
        return answer;
      });
    });
    REQUIRE(review_command(session, paths, true));
    paths.front() += 'y';
    const auto rejected = review_command(session, paths, true);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().error == "bad_request");
  }
  os::close_local(*port);
  CHECK(received == std::vector<std::size_t>{1'000'000 + 32 + 1});
}

TEST_CASE("a lost set add reply leaves one pending commit while status and focus work") {
  const Fixture f;
  const auto tree = session_tree(f.root);
  auto map = server::MapServer::start({.root = f.root,
                                       .scan = server::disk_scanner(2),
                                       .token = "test",
                                       .agent_review_enabled = true});
  REQUIRE(map);
  auto& service = (*map)->service();
  service.wait_until_idle();
  auto port = os::bind_local(session_space(), tree, true);
  REQUIRE(port);
  SessionOwner owner(std::move(*port), f.root, "desktop", os::identity_of(f.root).value());
  SECTION("failure to start the second listener releases the first and both endpoints") {
    int calls = 0;
    const WorkerLauncher launch = [&](WorkerTask task) {
      if (++calls == 2) return std::jthread{};
      return std::jthread(std::move(task));
    };
    REQUIRE_FALSE(owner.start(**map, launch));
    CHECK(calls == 2);
    auto other = os::bind_local(session_space(), tree, true);
    REQUIRE(other);
    os::close_local(*other);
  }
  SECTION("the server can commit after the client's real receive deadline") {
    REQUIRE(owner.start(**map));
    const auto session = read_session(tree);
    REQUIRE(session);
    REQUIRE(session->revision);
    const auto before = *session->revision;
    {
      const auto blocked = server::MarkCommitTest::hold_publication(service);
      const auto lost =
          command({"set", "add", "--tree", tree, "--json", "--", f.root + "/a folder"}, 7);
      JsonFields fields(&lost);
      CHECK(fields.text("schema") == "maior.set.add/1");
      CHECK(fields.text("error") == "outcome_unknown");
      CHECK(fields.text("tree") == tree);
      CHECK(fields.count("scan_id") == session->scan);
      CHECK(fields.text("message").contains("maior set list --tree " + tree));
      const auto busy = command({"set", "list", "--tree", tree, "--json"}, 1);
      CHECK(JsonFields(&busy).text("error") == "review_busy");
      const auto live = reuse_session(f.root, true);
      REQUIRE(live);
      CHECK(live->revision == before);
      CHECK(live->instance == session->instance);
    }
    owner.stop();
    const auto committed = service.delete_set(false);
    REQUIRE(committed);
    REQUIRE(committed->members.size() == 1);
    CHECK(committed->members.front().path == f.root + "/a folder");
    CHECK(committed->revision == before + 1);
    REQUIRE(service.undo_set(before + 1));
    CHECK(service.delete_set(false)->members.empty());
    CHECK_FALSE(service.undo_set(before + 2));
  }
}

TEST_CASE("set add distinguishes no delivery, wrong peer, refusal and an incomplete answer") {
  const Fixture f;
  const auto session = f.mock_session();
  const std::vector<std::string> paths{f.root + "/a folder"};
  const auto unsent = review_command(session, paths, true);
  REQUIRE_FALSE(unsent);
  CHECK(unsent.error().error == "request_not_sent");
  auto port = os::bind_local(session_space(), session.tree);
  REQUIRE(port);
  std::vector<std::string> received;
  {
    std::jthread listener([&](std::stop_token stop) {
      os::listen_local(port->endpoint, stop, [&](std::string_view request) {
        received.emplace_back(request);
        if (request.ends_with(R"({"op":"set.list"})"))
          return std::string(R"({"scan_id":7,"revision":5})");
        if (received.size() == 1) return std::string{};
        if (received.size() == 2) return std::string(R"({"scan_id":7,"revision":6,"results":[]})");
        return std::string(R"({"error":"stale_revision","message":"Changed."})");
      });
    });
    auto stale = session;
    ++stale.started;
    const auto rejected = review_command(stale, paths, true);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().error == "stale_session");
    for (bool json : {true, false}) {
      const auto lost = review_command(session, paths, json);
      REQUIRE_FALSE(lost);
      CHECK(lost.error().error == "outcome_unknown");
      CHECK(lost.error().code == 7);
    }
    auto older = session;
    older.revision.reset();
    const auto conflict = review_command(older, paths, true);
    REQUIRE_FALSE(conflict);
    CHECK(conflict.error().error == "stale_revision");
  }
  os::close_local(*port);
  REQUIRE(received.size() == 4);
  CHECK(received[0] == received[1]);
  CHECK(received[2].ends_with(R"({"op":"set.list"})"));
  CHECK(received[3] == received[0]);
}

TEST_CASE("session status never scans and command errors are one JSON object") {
  const Fixture f;
  const auto initial = command({"status", "--json"}, 3);
  JsonFields fields(&initial);
  CHECK(fields.text("schema") == "maior.status/1");
  REQUIRE(fields.get("sessions")->array());
  CHECK(fields.get("sessions")->array()->empty());
  const auto missing = command({"open", f.root + "/absent", "--json", "--no-open"}, 4);
  CHECK(JsonFields(&missing).text("error") == "not_found");
  const auto refused = command({"open", "--allow-delete", f.root, "--json"}, 2);
  CHECK(JsonFields(&refused).text("error") == "usage");
  const auto wrong = command({"status", "--tree", "l-1234567890abcdef", "--json"}, 3);
  CHECK(JsonFields(&wrong).text("error") == "no_session");
  CHECK_FALSE(fs::exists(f.home.path() / ".local/state/maior/scans.json"));
}

TEST_CASE("a drive without its root slash is not a local session path", "[windows]") {
  const Fixture f;
  const auto drive = f.root.substr(0, 2);
  for (const auto& path : {drive, drive + "folder"}) {
    const auto invalid = command({"open", path, "--json", "--no-open"}, 2);
    CHECK(JsonFields(&invalid).text("error") == "usage");
  }
}

TEST_CASE("desktop session is reused and focused without returning its URL or replacing the scan") {
  const Fixture f;
  Helper first(f.root);
  REQUIRE(first.event() == "ready");
  const auto open = command({"open", f.root + "/.", "--wait", "--json"});
  JsonFields answer(&open);
  CHECK(answer.text("schema") == "maior.open/1");
  CHECK(answer.text("root_path") == f.root);
  CHECK(answer.text("state") == "ready");
  CHECK(answer.text("tree") == session_tree(f.root));
  CHECK(first.event() == "focus");
  Helper duplicate(f.root);
  REQUIRE(duplicate.event() == "reused");
  duplicate.close();
  CHECK(first.event() == "focus");
  const auto now = read_session(answer.text("tree"));
  REQUIRE(now);
  CHECK(now->pid == first.child.pid);
  CHECK(now->scan == answer.count("scan_id"));
  REQUIRE(answer.ok());
  auto stale = *now;
  stale.instance.assign(32, 'f');
  const auto outdated = send_session(stale, "focus");
  REQUIRE_FALSE(outdated);
  CHECK(outdated.error().error == "stale_session");
  CHECK_FALSE(send_session(*now, "delete"));
  CHECK_FALSE(send_session(*now, "confirm"));
  CHECK_FALSE(send_session(*now, "GET /api/v1/status"));
  first.close();
  CHECK_FALSE(read_session(now->tree));
  Helper restarted(f.root);
  REQUIRE(restarted.event() == "ready");
  const auto current = read_session(now->tree);
  REQUIRE(current);
  CHECK(now->tree == current->tree);
  CHECK(now->instance != current->instance);
  CHECK_FALSE(send_session(*now, "focus"));
  restarted.close();
}

TEST_CASE("simultaneous desktop helpers share a single local owner") {
  const Fixture f;
  Helper left(f.root);
  Helper right(f.root);
  const auto a = left.event();
  const auto b = right.event();
  CHECK(std::ranges::count(std::array{a, b}, "ready") == 1);
  CHECK(std::ranges::count(std::array{a, b}, "reused") == 1);
  const auto found = sessions();
  REQUIRE(found);
  CHECK(found->size() == 1);
  if (a == "ready") {
    right.close();
    left.close();
  } else {
    left.close();
    right.close();
  }
}

TEST_CASE("two roots have independent lifetimes and exact lookup") {
  const Fixture f;
  const auto folder = f.root + "/a folder";
  Helper first(f.root);
  REQUIRE(first.event() == "ready");
  Helper second(folder);
  REQUIRE(second.event() == "ready");
  const auto list = command({"status", "--json"});
  JsonFields fields(&list);
  CHECK(fields.get("sessions")->array()->size() == 2);
  const auto open = command({"open", folder, "--wait", "--json"});
  CHECK(JsonFields(&open).text("tree") == session_tree(folder));
  CHECK(second.event() == "focus");
  second.close();
  const auto remaining = sessions();
  REQUIRE(remaining);
  REQUIRE(remaining->size() == 1);
  CHECK(remaining->front().root == f.root);
  first.close();
}

TEST_CASE("moving one live root does not hide another root from status or review") {
  const Fixture f;
  const auto moving = f.root + "/a folder";
  const auto stable = f.root + "/other";
  test::write_file(f.data.path() / "other/another/log", 500);
  Helper first(moving);
  REQUIRE(first.event() == "ready");
  Helper second(stable);
  REQUIRE(second.event() == "ready");
  (void)command({"open", moving, "--no-open", "--wait", "--json"});
  (void)command({"open", stable, "--no-open", "--wait", "--json"});
  fs::rename(moving, f.root + "/moved");
  const auto list = command({"status", "--json"});
  const auto* live = JsonFields(&list).get("sessions")->array();
  REQUIRE(live);
  REQUIRE(live->size() == 1);
  CHECK(JsonFields(&live->front()).text("tree") == session_tree(stable));
  const auto explicit_old = command({"status", "--json", "--tree", session_tree(moving)}, 6);
  CHECK(JsonFields(&explicit_old).text("error") == "unverified_session");
  (void)command({"set", "add", "--json", "--", stable + "/another"});
  const auto marked = command({"set", "list", "--json", "--tree", stable});
  CHECK(JsonFields(&marked).count("present") == 1);
  fs::rename(f.root + "/moved", moving);
  const auto restored = sessions();
  REQUIRE(restored);
  CHECK(restored->size() == 2);
  second.close();
  first.close();
}

TEST_CASE("relative folder names that start like ids are usable across commands") {
  const Fixture f;
  struct RestoreDirectory {
    fs::path before = fs::current_path();
    ~RestoreDirectory() {
      std::error_code ignored;
      fs::current_path(before, ignored);
    }
  } restore;
  fs::current_path(f.data.path());
  for (const std::string name : {"h-project", "l-project", "s-project", "h-1234567890"}) {
    INFO(name);
    const auto path = f.root + "/" + name;
    test::write_file(f.data.path() / name / "log", 50);
    Helper helper(path);
    REQUIRE(helper.event() == "ready");
    const auto opened = command({"open", name, "--no-open", "--wait", "--json"});
    CHECK(JsonFields(&opened).text("tree") == session_tree(path));
    const bool remote_id = name == "h-1234567890";
    if (remote_id) (void)command({"status", "--tree", name, "--json"}, 2);
    const auto selector = remote_id ? "./" + name : name;
    (void)command({"status", "--json", "--tree", selector});
    const auto listed = command({"set", "list", "--json", "--tree", selector});
    CHECK(JsonFields(&listed).text("tree") == session_tree(path));
    helper.close();
  }
}

TEST_CASE("a replaced local root and an obsolete instance are rejected") {
  const Fixture f;
  const auto folder = f.root + "/a folder";
  Helper helper(folder);
  REQUIRE(helper.event() == "ready");
  (void)command({"open", folder, "--no-open", "--wait", "--json"});
  const auto prior = reuse_session(folder, false);
  REQUIRE(prior);
  fs::rename(folder, f.root + "/old");
  fs::create_directory(folder);
  CHECK_FALSE(send_session(*prior, "focus"));
  const auto refused = command({"open", folder, "--no-open", "--json"}, 6);
  CHECK(JsonFields(&refused).text("error") == "unverified_session");
  helper.close();
}

TEST_CASE("remote, runner and standalone servers stay out of local discovery") {
  const Fixture f;
  for (const std::string flag : {"--exit-on-eof", "--from-runner", "--standalone"}) {
    Helper hidden(f.root, {flag});
    REQUIRE(hidden.line().starts_with("http://127.0.0.1:"));
    const auto listed = sessions();
    REQUIRE(listed);
    CHECK(listed->empty());
    if (flag == "--exit-on-eof") hidden.close();
  }
}

TEST_CASE("an ordinary server can be found with no new scan") {
  const Fixture f;
  Helper normal(f.root, {});
  REQUIRE(normal.line().starts_with("http://127.0.0.1:"));
  const auto existing = command({"open", "--no-open", "--json", "--wait", "--", f.root});
  CHECK(JsonFields(&existing).text("mode") == "serve");
  const auto found = read_session(session_tree(f.root));
  REQUIRE(found);
  CHECK(found->pid == normal.child.pid);
}

TEST_CASE("headless open starts one background scan for a new root and reuses it") {
  const Fixture f;
  const auto opened = command({"open", "--no-open", "--json", "--wait", "--", f.root});
  const auto current = reuse_session(f.root, false);
  REQUIRE(current);
  REQUIRE(current->mode == "background");
  struct StopBackground {
    const Session& owner;
    ~StopBackground() {
      const auto still_open = read_session(owner.tree);
      if (still_open && still_open->instance == owner.instance && still_open->root == owner.root &&
          still_open->pid == owner.pid)
        (void)os::terminate(owner.pid);
    }
  };
  {
    StopBackground stop{*current};
    JsonFields first(&opened);
    CHECK(first.text("mode") == "background");
    CHECK(first.text("state") == "ready");
    CHECK_FALSE(first.boolean("delete_enabled"));
    CHECK(first.text("tree") == current->tree);
    const auto reused = command({"open", "--json", "--no-open", f.root});
    CHECK(JsonFields(&reused).count("scan_id") == first.count("scan_id"));
    CHECK(first.ok());
  }
  REQUIRE(test::wait_until([&] { return !read_session(current->tree); }));
}

TEST_CASE("session review has no delete, confirmation, arbitrary request or implicit scan") {
  const Fixture f;
  for (const std::string action : {"delete", "clear", "remove", "undo", "keep", "confirm"}) {
    const auto reply = command({"set", action, "--json"}, 2);
    CHECK(JsonFields(&reply).text("error") == "usage");
  }
  (void)command({"set", "add", "--json"}, 2);
  (void)command({"set", "list", "--json", "--tree", "h-1234567890"}, 2);
  (void)command({"set", "add", "--json", "--allow-delete", f.root}, 2);
  (void)command({"set", "add", "--json", "--", f.root + "/link/../file"}, 2);
  (void)command({"set", "list", "--json"}, 3);
  (void)command({"set", "add", "--json", "--", f.root}, 3);
  CHECK_FALSE(fs::exists(f.home.path() / ".local/state/maior/scans.json"));
}

TEST_CASE("a session can restart after an abrupt exit without accepting the previous incarnation") {
  const Fixture f;
  Helper first(f.root);
  REQUIRE(first.event() == "ready");
  const auto original = reuse_session(f.root, false);
  REQUIRE(original);
  REQUIRE(os::kill_process(first.child.pid));
  const auto stopped = os::wait_child(first.child.pid);
  first.child.pid = 0;
  REQUIRE(stopped);
  CHECK_FALSE(read_session(original->tree));
  Helper next(f.root);
  REQUIRE(next.event() == "ready");
  const auto current = reuse_session(f.root, false);
  REQUIRE(current);
  CHECK(current->tree == original->tree);
  CHECK(current->instance != original->instance);
  CHECK_FALSE(send_session(*original, "focus"));
  next.close();
}

TEST_CASE("session review refuses overlapping roots until the caller picks one") {
  const Fixture f;
  const auto folder = f.root + "/a folder";
  Helper first(f.root);
  REQUIRE(first.event() == "ready");
  Helper second(folder);
  REQUIRE(second.event() == "ready");
  const auto listed = command({"set", "list", "--json"}, 2);
  CHECK(JsonFields(&listed).text("error") == "ambiguous_tree");
  const auto reply = command({"set", "add", "--json", "--", folder + "/日本.txt"}, 2);
  CHECK(JsonFields(&reply).text("error") == "ambiguous_tree");
  (void)command({"set", "add", "--tree", session_tree(folder), "--json", "--", f.root}, 4);
  second.close();
  first.close();
}

// Compare the entire shared object, including optional and nested fields. The
// CLI envelope has its own routing information and two capability flags.
JsonValue matching_review(Helper& helper) {
  const auto cli = command({"set", "list", "--json"});
  httplib::Client page("127.0.0.1", helper.port);
  const httplib::Headers auth{{"X-Maior-Token", helper.token}};
  const auto reply = page.Get("/api/v1/set", auth);
  REQUIRE(reply);
  REQUIRE(reply->status == 200);
  const auto http = parse_json(reply->body);
  REQUIRE(http);
  REQUIRE(http->object());
  REQUIRE(cli.object());
  JsonFields fields(&cli);
  CHECK(fields.text("schema") == "maior.set.list/1");
  CHECK(fields.text("tree") == session_tree(fields.text("root_path")));
  CHECK(fields.boolean("review_enabled"));
  CHECK_FALSE(fields.boolean("delete_enabled"));
  REQUIRE(fields.ok());
  CHECK(cli.object()->size() == http->object()->size() + 5);
  for (const auto& member : *http->object()) {
    INFO(member.key);
    const auto* value = cli.find(member.key);
    REQUIRE(value);
    JsonWriter expected, actual;
    write_json(expected, member.value);
    write_json(actual, *value);
    CHECK(actual.text() == expected.text());
  }
  return cli;
}

TEST_CASE("session review lists share the map's hard link and recognition details") {
  const Fixture f;
  const fs::path root(f.root);  // macOS may spell TMPDIR through a symlink.
  const auto modules = root / "project/node_modules";
  test::write_file(root / "project/package.json", 10);
  test::write_file(modules / "package/index.js", 16384);
  fs::create_hard_link(modules / "package/index.js", root / "survivor.js");
  Helper helper(f.root);
  REQUIRE(helper.event() == "ready");
  (void)command({"open", f.root, "--no-open", "--wait", "--json"});
  const auto empty = matching_review(helper);
  CHECK_FALSE(empty.find("hard_links"));
  (void)command({"set", "add", "--json", "--", modules.generic_string()});
  REQUIRE(test::wait_until([&] {
    const auto view = command({"set", "list", "--json"});
    JsonFields fields(&view);
    REQUIRE(fields.boolean("hard_links"));
    const auto* members = fields.get("members")->array();
    REQUIRE(members);
    REQUIRE(members->size() == 1);
    const auto* rule = JsonFields(&members->front()).optional("rule");
    if (!rule) return false;
    CHECK(JsonFields(rule).text("id") == "developer-tools/node-modules");
    return true;
  }));
  (void)matching_review(helper);
  helper.close();
}

TEST_CASE("review JSON stays identical for exclusions, missing members and paused replacements") {
  const Fixture f;
  const fs::path root(f.root);
  const auto gone = root / "gone";
  const auto changed = root / "was-file";
  const auto directory = root / "plain";
  const auto excluded = directory / "keep.bin";
  test::write_file(gone / "a", 900);
  test::write_file(changed, 1000);
  test::write_file(directory / "another.bin", 1600);
  test::write_file(excluded, 700);
  Helper helper(f.root);
  REQUIRE(helper.event() == "ready");
  (void)command({"open", f.root, "--no-open", "--wait", "--json"});
  (void)command({"set", "add", "--json", "--", directory.generic_string(), gone.generic_string(),
                 changed.generic_string()});
  const auto before = matching_review(helper);
  const auto scan = JsonFields(&before).count("scan_id");
  const auto revision = JsonFields(&before).count("revision");
  httplib::Client page("127.0.0.1", helper.port);
  const httplib::Headers auth{{"X-Maior-Token", helper.token}};
  const auto response =
      page.Get("/api/v1/resolve", httplib::Params{{"path", excluded.generic_string()}}, auth);
  REQUIRE(response);
  REQUIRE(response->status == 200);
  const auto resolved = parse_json(response->body);
  REQUIRE(resolved);
  const auto id = JsonFields(&*resolved).count("id");
  const auto kept = page.Post(
      std::format("/api/v1/set/keep?id={}&scan={}&revision={}", id, scan, revision), auth);
  REQUIRE(kept);
  REQUIRE(kept->status == 200);
  const auto with_keep = matching_review(helper);
  CHECK(JsonFields(&with_keep).count("kept") == 1);
  fs::rename(gone, root / "moved");
  fs::rename(changed, root / "original");
  test::write_file(changed / "different.bin", 500);
  const auto rescan = page.Post("/api/v1/rescan", auth);
  REQUIRE(rescan);
  REQUIRE(rescan->status == 202);
  REQUIRE(test::wait_until([&] {
    const auto current = read_session(session_tree(f.root));
    return current && current->state == "ready" && current->scan && *current->scan != scan;
  }));
  const auto after = matching_review(helper);
  JsonFields fields(&after);
  CHECK(fields.count("present") == 1);
  CHECK(fields.count("places") == 3);
  CHECK(fields.count("kept") == 1);
  const auto* members = fields.get("members")->array();
  REQUIRE(members);
  CHECK(std::ranges::count_if(*members, [](const auto& m) { return m.find("paused_id"); }) == 1);
  CHECK(std::ranges::count_if(*members, [](const auto& m) {
          return m.find("id")->is_null() && !m.find("paused_id");
        }) == 1);
  helper.close();
}

TEST_CASE("session review marks a batch without delete rights or changes to the scanned files") {
  const Fixture f;
  const auto build = f.root + "/a folder";
  const auto out = f.root + "/out";
  test::write_file(f.data.path() / "out/kept.exe", 100);
  Helper helper(f.root);
  REQUIRE(helper.event() == "ready");
  const auto opened = command({"open", f.root, "--no-open", "--wait", "--json"});
  JsonFields start(&opened);
  REQUIRE(start.boolean("review_enabled"));
  CHECK_FALSE(start.boolean("delete_enabled"));
  const auto id = start.text("tree");
  const auto initial = command({"set", "list", "--tree", id, "--json"});
  JsonFields empty(&initial);
  CHECK(empty.text("schema") == "maior.set.list/1");
  CHECK(empty.count("places") == 0);
  const auto revision = empty.count("revision");
  REQUIRE(empty.ok());

  const auto invalid =
      command({"set", "add", "--tree", id, "--json", "--", build, out + "/missing"}, 4);
  CHECK(JsonFields(&invalid).text("error") == "not_found");
  const auto unchanged = command({"set", "--json"});
  CHECK(JsonFields(&unchanged).count("revision") == revision);
  const auto added = command({"set", "add", "--tree", id, "--json", "--", build, out, out});
  JsonFields marked(&added);
  CHECK(marked.text("schema") == "maior.set.add/1");
  CHECK(marked.count("scan_id") == start.count("scan_id"));
  CHECK(marked.count("revision") == revision + 1);
  const auto* results = marked.get("results");
  REQUIRE(results);
  REQUIRE(results->array());
  REQUIRE(results->array()->size() == 3);
  CHECK(JsonFields(&results->array()->at(0)).text("result") == "added");
  CHECK(JsonFields(&results->array()->at(2)).text("result") == "duplicate");
  const auto retry = command({"set", "add", "--json", "--", out, build + "/日本.txt"});
  JsonFields repeated(&retry);
  CHECK(repeated.count("revision") == revision + 1);
  const auto* statuses = repeated.get("results");
  REQUIRE(statuses);
  REQUIRE(statuses->array());
  REQUIRE(statuses->array()->size() == 2);
  CHECK(JsonFields(&statuses->array()->at(0)).text("result") == "present");
  CHECK(JsonFields(&statuses->array()->at(1)).text("result") == "inside");

  const auto owner = read_session(id);
  REQUIRE(owner);
  JsonWriter batch(JsonWriter::Style::compact);
  batch.begin_object();
  batch.key("op");
  batch.string("set.add");
  batch.key("scan_id");
  batch.integer(start.count("scan_id"));
  batch.key("revision");
  batch.integer(revision);
  batch.key("paths");
  batch.begin_array();
  batch.string(out);
  batch.end_array();
  batch.end_object();
  const auto refused = send_session(*owner, batch.text());
  REQUIRE(refused);
  const auto conflict = parse_json(*refused);
  REQUIRE(conflict);
  CHECK(JsonFields(&*conflict).text("error") == "stale_revision");
  const auto dangerous = send_session(*owner, R"({"op":"set.delete"})");
  REQUIRE(dangerous);
  const auto rejected = parse_json(*dangerous);
  REQUIRE(rejected);
  CHECK(JsonFields(&*rejected).text("error") == "bad_request");
  const auto final_list = command({"set", "list", "--tree", f.root, "--json"});
  CHECK(JsonFields(&final_list).count("places") == 2);
  CHECK(JsonFields(&final_list).count("revision") == revision + 1);
  httplib::Client page("127.0.0.1", helper.port);
  const httplib::Headers auth{{"X-Maior-Token", helper.token}};
  const auto live = page.Get("/api/v1/set", auth);
  REQUIRE(live);
  REQUIRE(live->status == 200);
  const auto list = parse_json(live->body);
  REQUIRE(list);
  CHECK(JsonFields(&*list).count("places") == 2);
  const auto stale = page.Post(std::format("/api/v1/set/undo?revision={}", revision), auth);
  REQUIRE(stale);
  CHECK(stale->status == 409);
  const auto undo = page.Post(std::format("/api/v1/set/undo?revision={}", revision + 1), auth);
  REQUIRE(undo);
  REQUIRE(undo->status == 200);
  const auto undone = command({"set", "list", "--tree", id, "--json"});
  CHECK(JsonFields(&undone).count("places") == 0);
  CHECK(fs::file_size(f.data.path() / "out/kept.exe") == 100);
  CHECK(fs::file_size(f.data.path() / "a folder/日本.txt") == 30);
  helper.close();
}

}  // namespace
}  // namespace maior::cli
