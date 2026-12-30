#include "server/last_scan.h"

#include <catch2/catch_test_macros.hpp>
#include <condition_variable>
#include <cstdlib>
#include <format>

#include "api/api.h"
#include "scan/os.h"
#include "server/service.h"
#include "server/state_file.h"
#include "support/files.h"
#include "support/sample_tree.h"
#include "support/system.h"
#include "support/temp_dir.h"
#include "tree/builder.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

ScanOutcome complete(const std::string&, ScanProgress&, std::stop_token) {
  return ScanOutcome{.tree = test::sample_tree(), .errors = 2};
}

// Waits in the scan until it is stopped.
std::expected<ScanOutcome, std::string> blocked(const std::string&, ScanProgress&,
                                                std::stop_token stop) {
  std::mutex mutex;
  std::unique_lock lock(mutex);
  std::condition_variable_any cv;
  cv.wait(lock, stop, [] { return false; });
  return std::unexpected("stopped");
}

CacheOptions options_in(const test::TempDir& temp) {
  return {.file = temp.path() / "cache" / "key.shape", .key = 42};
}

void save_first(const CacheOptions& options) {
  Service server("/r", complete, nullptr, nullptr, {}, {}, {}, options);
  CHECK(server.start_rescan() == api::RescanStart::started);
  server.wait_until_idle();
  REQUIRE(server.ready());
}

api::Response call(Service& server, std::string method, const std::string& path,
                   std::vector<std::pair<std::string, std::string>> params = {}) {
  const api::Api api(server, {.token = "abc", .port = 1234}, {});
  return api.handle({.method = std::move(method),
                     .path = "/api/v1/" + path,
                     .params = std::move(params),
                     .host = "localhost:1234",
                     .token = "abc"});
}

TEST_CASE("a start shows the shape of the last scan until the first tree", "[threads]") {
  const test::TempDir temp;
  const auto options = options_in(temp);
  save_first(options);
  REQUIRE(fs::exists(options.file));
  CHECK(fs::file_size(options.file) <= store::kShapeMaxBytes);

  Service server("/r", blocked, nullptr, nullptr, {}, {}, {}, options);
  CHECK_FALSE(server.ready());
  auto status = server.status();
  REQUIRE(status.shape);
  CHECK_FALSE(status.shape->named);
  CHECK(status.last_scan_saved);
  const auto map = server.shape_map(800, 600, 0, 0);
  REQUIRE(map);
  REQUIRE(map->rects.size() == 7);  // the empty folder has no size
  CHECK(map->rects[0].box == treemap::Rect{0, 0, 800, 600});
  CHECK(map->labels.empty());
  const auto body = call(server, "GET", "shape", {{"w", "800"}, {"h", "600"}});
  CHECK(body.status == 200);
  CHECK(body.body.starts_with(R"({"finished_unix_ms":)"));
  CHECK(body.body.contains(R"("rects":[[0,-1,0,1,-1,0,0,800,600,-1],)"));
  CHECK(call(server, "GET", "node", {{"id", "1"}}).status == 503);

  CHECK(server.start_rescan() == api::RescanStart::started);
  // "/r" does not exist: the guided pass ends at once and finds nothing.
  for (int i = 0; i < 500 && !server.status().shape->named; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  status = server.status();
  REQUIRE(status.shape);
  CHECK(status.shape->named);
  CHECK(status.scanning);
  CHECK(status.scanning->expected);
  CHECK(server.cancel_scan());
  server.wait_until_idle();
  CHECK(server.status().shape);
  CHECK(server.status().cancelled);
}

TEST_CASE("the first tree drops the shape and saves a new one", "[threads]") {
  const test::TempDir temp;
  const auto options = options_in(temp);
  save_first(options);
  const auto before = store::load(options.file, options.key);
  REQUIRE(before);
  Service server("/r", complete, nullptr, nullptr, {}, {}, {}, options);
  REQUIRE(server.status().shape);
  CHECK(server.start_rescan() == api::RescanStart::started);
  server.wait_until_idle();
  REQUIRE(server.ready());
  CHECK_FALSE(server.status().shape);
  CHECK(server.status().last_scan_saved);
  CHECK_FALSE(server.shape_map(10, 10, 0, 0));
  CHECK(call(server, "GET", "shape", {{"w", "10"}, {"h", "10"}}).status == 404);
  const auto after = store::load(options.file, options.key);
  REQUIRE(after);
  CHECK(after->salt != before->salt);
  CHECK(after->blocks.size() == before->blocks.size());
}

TEST_CASE("forget drops the shape and covers the scan in flight", "[threads]") {
  const test::TempDir temp;
  const auto options = options_in(temp);
  save_first(options);
  {
    Service server("/r", complete, nullptr, nullptr, {}, {}, {}, options);
    CHECK(server.start_rescan() == api::RescanStart::started);
    CHECK(call(server, "POST", "cache/forget").status == 204);
    CHECK_FALSE(server.status().shape);
    server.wait_until_idle();
    CHECK(server.ready());
    CHECK_FALSE(server.status().last_scan_saved);
  }
  CHECK_FALSE(fs::exists(options.file));
  save_first(options);
  CHECK(fs::exists(options.file));
}

TEST_CASE("the opt-out neither reads nor writes the shape", "[threads]") {
  const test::TempDir temp;
  auto options = options_in(temp);
  save_first(options);
  const auto before = test::read_text(options.file);
  options.enabled = false;
  Service server("/r", complete, nullptr, nullptr, {}, {}, {}, options);
  CHECK_FALSE(server.status().shape);
  CHECK_FALSE(server.status().last_scan_saved);
  CHECK(server.start_rescan() == api::RescanStart::started);
  server.wait_until_idle();
  CHECK(test::read_text(options.file) == before);
}

TEST_CASE("a shape older than 30 days or from the future is not used") {
  const test::TempDir temp;
  const auto options = options_in(temp);
  save_first(options);
  const auto saved = store::load(options.file, options.key);
  REQUIRE(saved);
  const auto now = saved->finished_unix_ms;
  CHECK(LastScan(options).open(now));
  CHECK_FALSE(LastScan(options).open(now - 1));
  CHECK_FALSE(LastScan(options).open(now + 30ULL * 24 * 3600 * 1000 + 1));
  CHECK_FALSE(LastScan(CacheOptions{.file = options.file, .key = 43}).open(now));
}

TEST_CASE("the key and the file differ for the runner, the root and the mounts") {
  const std::vector<std::string> cross{"/r/mount"};
  const auto serve = last_scan_key("/r", {}, false);
  CHECK(serve != last_scan_key("/r", {}, true));
  CHECK(serve != last_scan_key("/s", {}, false));
  CHECK(serve != last_scan_key("/r", cross, false));
  CHECK(last_scan_key("/ra", {}, false) !=
        last_scan_key("/r", std::vector<std::string>{"a"}, false));
  const test::TempDir temp;
  const test::TempHome home(temp.path());
  const auto plain = last_scan_options("/r", {}, false, false);
  const auto runner = last_scan_options("/r", {}, false, true);
  REQUIRE(plain);
  REQUIRE(runner);
  CHECK(plain->enabled);
  CHECK(plain->file.parent_path() == runner->file.parent_path());
  CHECK(plain->file != runner->file);
  CHECK(plain->file.filename() == std::format("{:016x}.shape", serve));
  CHECK_FALSE(plain->protected_folders.empty());
  CHECK_FALSE(last_scan_options("/r", {}, true, false)->enabled);
  REQUIRE(write_state_file(temp.path() / ".config" / "maior" / "settings.toml",
                           "[cache]\nlast_scan = false\n"));
  CHECK_FALSE(last_scan_options("/r", {}, false, false)->enabled);
}

TEST_CASE("an odd $HOME turns the shape off") {
  const test::TempDir temp;
  for (const std::string& home : {std::string("relative/home"), std::string("/"),
                                  fs::canonical(temp.path()).generic_string() + "/../x"}) {
    CAPTURE(home);
    const test::TempHome guard(home);
    CHECK_FALSE(last_scan_options("/r", {}, false, false));
  }
}

#if defined(_WIN32)
TEST_CASE("a Windows profile without HOME can save, reopen and forget its own preview") {
  const test::TempDir temp;
  const auto profile = fs::canonical(temp.path()) / L"Test User Ю";
  REQUIRE(fs::create_directory(profile));
  const auto folder = profile / ".config" / "maior";
  const RulePaths paths{folder / "rules", folder / "settings.toml", profile.generic_string()};
  // The Windows CRT unsets HOME for an empty value. Use only a temporary profile.
  const test::TempHome home(fs::path{});
  REQUIRE(std::getenv("HOME") == nullptr);
  const auto options = last_scan_options("C:/", {}, false, false, paths);
  REQUIRE(options);
  CHECK(options->enabled);
  CHECK(options->file.parent_path() == profile / ".cache" / "maior" / "last-scan");
  CHECK_FALSE(last_scan_options("C:/", {}, false, false, std::nullopt));
  for (const auto* invalid : {"C:/", "relative/path", "C:/first/../other", "//host/share"}) {
    auto other = paths;
    other.home = invalid;
    CHECK_FALSE(last_scan_options("C:/", {}, false, false, other));
  }
  const auto estimates = profile / ".local" / "state" / "maior" / "scans.json";
  const auto marks = estimates.parent_path() / "delete-set.json";
  test::write_text(estimates, "estimates");
  test::write_text(marks, "marks");
  save_first(*options);
  REQUIRE(fs::exists(options->file));
  const auto saved = test::read_text(options->file);
  const auto disabled = last_scan_options("C:/", {}, true, false, paths);
  REQUIRE(disabled);
  CHECK_FALSE(disabled->enabled);
  save_first(*disabled);
  CHECK(test::read_text(options->file) == saved);
  REQUIRE(write_state_file(paths.settings_file, "[cache]\nlast_scan = false\n"));
  CHECK_FALSE(last_scan_options("C:/", {}, false, false, paths)->enabled);
  REQUIRE(write_state_file(paths.settings_file, "[cache]\nlast_scan = true\n"));
  Service server("/r", complete, nullptr, nullptr, {}, {}, {},
                 last_scan_options("C:/", {}, false, false, paths));
  REQUIRE(server.status().shape);
  CHECK(server.status().last_scan_saved);
  CHECK(call(server, "GET", "status").body.contains(R"("last_scan_saved":true)"));
  CHECK(call(server, "POST", "cache/forget").status == 204);
  CHECK_FALSE(server.status().shape);
  CHECK_FALSE(server.status().last_scan_saved);
  CHECK_FALSE(fs::exists(options->file));
  CHECK(test::read_text(estimates) == "estimates");
  CHECK(test::read_text(marks) == "marks");
}

TEST_CASE("a native Windows HOME can only confirm the same preview profile") {
  const test::TempDir temp;
  const test::TempHome guard(temp.path());
  REQUIRE(::_putenv_s("HOME", R"(C:\Users\Test)") == 0);
  CHECK(preview_home_matches("C:/Users/Test"));
  CHECK_FALSE(preview_home_matches("C:/Users/Other"));
  REQUIRE(::_putenv_s("HOME", R"(C:/Users\Test\..\Other)") == 0);
  CHECK_FALSE(preview_home_matches(R"(C:/Users\Test\..\Other)"));
  CHECK_FALSE(preview_home_matches("C:/Users/Other"));
}
#endif

tree::Tree home_tree(const std::string& root) {
  tree::TreeBuilder b(root);
  const auto documents = b.add_dir(tree::kRoot, "Documents");
  b.add_file(documents, "secret.txt", 200, 200);
  const auto library = b.add_dir(tree::kRoot, "Library");
  b.add_file(library, "big", 100, 100);
  return std::move(b).build();
}

std::size_t without_hash(const store::Shape& shape) {
  return static_cast<std::size_t>(
      std::ranges::count(shape.blocks, std::uint64_t{0}, &store::ShapeBlock::hash));
}

TEST_CASE("a home through a link still guards its protected folders", "[posix]") {
  const test::TempDir temp;
  const fs::path real = fs::canonical(temp.path()) / "real";
  fs::create_directory(real);
  fs::create_directory_symlink(real, temp.path() / "link");
  const test::TempHome home(temp.path() / "link");
  const auto options = last_scan_options("/r", {}, false, false);
  REQUIRE(options);
  const auto shape = store::make_shape(home_tree(real.generic_string()), 1, store::new_salt(), 1,
                                       options->protected_folders);
  CHECK(without_hash(shape) == 2);  // the root and secret.txt
}

TEST_CASE("a home in another letter case still guards its protected folders", "[macos]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir temp;
  const fs::path real = fs::canonical(temp.path()) / "Real";
  fs::create_directory(real);
  const test::TempHome home((fs::canonical(temp.path()) / "REAL").generic_string());
  const auto options = last_scan_options("/r", {}, false, false);
  REQUIRE(options);
  const auto shape = store::make_shape(home_tree(real.generic_string()), 1, store::new_salt(), 1,
                                       options->protected_folders);
  CHECK(without_hash(shape) == 2);
}

TEST_CASE("a start removes the files of the full tree and of broken saves", "[posix]") {
  const test::TempDir temp;
  const fs::path dir = temp.path() / "last-scan";
  REQUIRE(make_private_dirs(dir));
  const auto dead = os::spawn(std::vector<std::string>{"/bin/sh", "-c", "exit 0"},
                              os::Output::discard, os::Output::discard);
  REQUIRE(dead);
  REQUIRE(os::wait_child(dead->pid));
  const std::string own = std::format("k.shape.{}.tmp", os::process_id());
  const std::string gone = std::format("k.shape.{}.tmp", dead->pid);
  for (const auto& name : {std::string("af63a24c860189fe.dtree"), std::string("x.dtree.77.tmp"),
                           std::string("notes.txt"), std::string("k.shape"), own, gone}) {
    test::write_text(dir / name, "x");
  }
  fs::create_directory(dir / "folder.dtree");
  test::write_text(temp.path() / "outside.dtree", "keep");
  fs::create_symlink(temp.path() / "outside.dtree", dir / "link.dtree");

  CHECK(remove_old_files(dir));
  CHECK_FALSE(fs::exists(dir / "af63a24c860189fe.dtree"));
  CHECK_FALSE(fs::exists(dir / "x.dtree.77.tmp"));
  CHECK_FALSE(fs::exists(dir / gone));
  CHECK_FALSE(fs::is_symlink(dir / "link.dtree"));
  CHECK(fs::exists(dir / "notes.txt"));
  CHECK(fs::exists(dir / "k.shape"));
  CHECK(fs::exists(dir / own));
  CHECK(fs::is_directory(dir / "folder.dtree"));
  CHECK(test::read_text(temp.path() / "outside.dtree") == "keep");

  CHECK(remove_old_files(temp.path() / "missing"));
  fs::permissions(dir, fs::perms::group_read | fs::perms::group_exec, fs::perm_options::add);
  test::write_text(dir / "again.dtree", "x");
  CHECK_FALSE(remove_old_files(dir));
  CHECK(fs::exists(dir / "again.dtree"));
}

}  // namespace
}  // namespace maior::server
