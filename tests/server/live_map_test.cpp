#include "server/live_map.h"

#if defined(__APPLE__)
#include <fcntl.h>
#endif

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <condition_variable>
#include <format>
#include <map>
#include <mutex>
#include <thread>

#include "api/api.h"
#include "query/treemap.h"
#include "scan/cross.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "server/live_folder.h"
#include "server/quick_pass.h"
#include "server/scan_tree.h"
#include "server/service.h"
#include "support/delete_fakes.h"
#include "support/disk_image.h"
#include "support/files.h"
#include "support/json_body.h"
#include "support/sample_tree.h"
#include "support/system.h"
#include "support/temp_dir.h"
#include "tree/builder.h"

// Sanitizers make a build several times slower: no time limit there.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define MAIOR_TEST_SANITIZED
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define MAIOR_TEST_SANITIZED
#endif

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

constexpr SipKey kSalt{3, 4};
constexpr std::uint64_t kGB = 1'000'000'000;

// A shape whose blocks are found by their path.
struct Shaped {
  std::shared_ptr<const store::Shape> shape;

  explicit Shaped(const tree::Tree& tree)
      : shape(std::make_shared<const store::Shape>(store::make_shape(tree, 1, kSalt, 1, {}))) {}

  [[nodiscard]] std::int64_t block(std::string_view path) const {
    const std::uint64_t hash = store::path_hash(kSalt, path);
    const auto at = std::ranges::find(shape->blocks, hash, &store::ShapeBlock::hash);
    REQUIRE(at != shape->blocks.end());
    return at - shape->blocks.begin();
  }
};

const api::LiveItem* find_item(const api::ScanMap& map, std::int64_t id) {
  const auto at = std::ranges::find(map.cells, id, &api::LiveItem::id);
  return at != map.cells.end() ? &*at : nullptr;
}

std::vector<api::LiveItem> children(const api::ScanMap& map, std::int64_t id) {
  std::vector<api::LiveItem> out;
  for (const api::LiveItem& cell : map.cells) {
    if (cell.parent == id && cell.id != 0) out.push_back(cell);
  }
  return out;
}

std::vector<api::LiveItem> tops(const api::ScanMap& map) { return children(map, 0); }

// The depth of a cell: 1 for a top cell.
int depth_of(const api::ScanMap& map, const api::LiveItem& cell) {
  int depth = 1;
  for (std::int64_t parent = cell.parent; parent != 0; ++depth) {
    const api::LiveItem* above = find_item(map, parent);
    REQUIRE(above != nullptr);
    parent = above->parent;
  }
  return depth;
}

const api::LiveItem& item_of(const api::ScanMap& map, std::int64_t id) {
  const api::LiveItem* item = find_item(map, id);
  INFO(id);
  REQUIRE(item != nullptr);
  return *item;
}

const api::LiveItem& top_named(const api::ScanMap& map, std::string_view name) {
  const auto at = std::ranges::find_if(
      map.cells, [&](const api::LiveItem& cell) { return cell.parent == 0 && cell.name == name; });
  INFO(name);
  REQUIRE(at != map.cells.end());
  return *at;
}

// /r/a (1 GB file fa), /r/b (10 GB file fb), /r/c (2 GB file fc).
tree::Tree three_folders() {
  tree::TreeBuilder b("/r");
  b.add_file(b.add_dir(tree::kRoot, "a"), "fa", kGB, kGB);
  b.add_file(b.add_dir(tree::kRoot, "b"), "fb", 10 * kGB, 10 * kGB);
  b.add_file(b.add_dir(tree::kRoot, "c"), "fc", 2 * kGB, 2 * kGB);
  return std::move(b).build();
}

os::Entry dir_entry(std::string_view name) { return {.name = name, .kind = os::Kind::dir}; }

// The walk by hand, on worker 0: the root is listed; `a` is read whole (nothing in it), the walk
// is in `b` with 4 GB counted and its new folder `x` not read; `c` is not reached.
std::map<std::string, std::uint32_t> walk_three(LiveTracker& tracker, std::uint64_t a_bytes) {
  tracker.begin(1);
  TrackCounters& counters = tracker.counters();
  counters.submitted(0, 0);
  std::map<std::string, std::uint32_t> tracks;
  for (const char* name : {"a", "b", "c"}) {
    const TrackAnswer answer = tracker.ask(0, 0, dir_entry(name), 0);
    REQUIRE(answer.track != kNoTrack);
    REQUIRE(answer.key == answer.track);
    counters.submitted(0, answer.track);
    tracks[name] = answer.track;
  }
  tracker.listed(0, 0);
  counters.finished(0, 0, true);
  const std::uint32_t a = tracks["a"];
  tracker.listed(0, a);
  counters.add_bytes(0, a, a_bytes);
  counters.finished(0, a, true);
  const std::uint32_t b = tracks["b"];
  // x is new since the shape: no track, it counts in b.
  const TrackAnswer x = tracker.ask(0, b, dir_entry("x"), 0);
  REQUIRE(x.track == kNoTrack);
  counters.submitted(0, b);
  tracker.listed(0, b);
  counters.add_bytes(0, b, 4 * kGB);
  counters.finished(0, b, true);
  return tracks;
}

TEST_CASE("live map: sizes, counted bytes and states by progress") {
  const Shaped shaped(three_folders());
  auto tracker = std::make_shared<LiveTracker>(shaped.shape);
  LiveMap live(tracker, std::nullopt);
  walk_three(*tracker, 3 * kGB);
  const api::ScanMap map = live.map(steady_clock::now());
  CHECK_FALSE(map.final);
  CHECK(map.before);
  CHECK_FALSE(map.total);
  REQUIRE(tops(map).size() == 3);
  const api::LiveItem& a = item_of(map, shaped.block("a"));
  const api::LiveItem& b = item_of(map, shaped.block("b"));
  const api::LiveItem& c = item_of(map, shaped.block("c"));
  CHECK((a.name == "a" && b.name == "b" && c.name == "c"));
  CHECK((a.state == 2 && a.size == 3 * kGB && a.counted == 3 * kGB));
  CHECK((b.state == 1 && b.size == 10 * kGB && b.counted == 4 * kGB));
  CHECK((c.state == 0 && c.size == 2 * kGB && c.counted == 0));
  // a is listed and fa was not there: gone, a has only its rest. The new folder x counts in the
  // rest of b; c has the blocks of the shape.
  const auto in_a = children(map, a.id);
  REQUIRE(in_a.size() == 1);
  CHECK((in_a[0].id == rest_id(a.id) && in_a[0].kind == 2 && in_a[0].state == 2));
  const auto in_b = children(map, b.id);
  REQUIRE(in_b.size() == 1);
  CHECK((in_b[0].id == rest_id(b.id) && in_b[0].counted == 4 * kGB && in_b[0].state == 1));
  const auto in_c = children(map, c.id);
  REQUIRE(in_c.size() == 1);
  CHECK(in_c[0].id == shaped.block("c/fc"));
  CHECK((in_c[0].size == 2 * kGB && in_c[0].state == 0 && in_c[0].kind == 0));
  CHECK(map.cells.front().id == b.id);
}

TEST_CASE("live map: a tracked folder of the shape has its old size as claim; a first run none") {
  const Shaped shaped(three_folders());
  LiveTracker tracker(shaped.shape);
  tracker.begin(1);
  CHECK(tracker.ask(0, 0, dir_entry("a"), 0).claim == kGB);
  CHECK(tracker.ask(0, 0, dir_entry("b"), 0).claim == 10 * kGB);
  CHECK(tracker.ask(0, 0, dir_entry("c"), 0).claim == 2 * kGB);
  CHECK(tracker.ask(0, 0, dir_entry("new"), 0).claim == 0);
  LiveTracker first(nullptr);
  first.begin(1);
  CHECK(first.ask(0, 0, dir_entry("a"), 0).claim == 0);
}

TEST_CASE("live map: the revision grows when a size changed, at most every 500 ms") {
  const Shaped shaped(three_folders());
  auto tracker = std::make_shared<LiveTracker>(shaped.shape);
  LiveMap live(tracker, std::nullopt);
  const auto tracks = walk_three(*tracker, kGB);
  const auto start = steady_clock::now();
  const auto first = live.status(start);
  CHECK(first.revision >= 1);
  CHECK_FALSE(first.final);
  tracker->counters().add_bytes(0, tracks.at("b"), 7 * kGB);
  CHECK(live.status(start + milliseconds(100)).revision == first.revision);
  const auto later = live.status(start + milliseconds(600));
  CHECK(later.revision > first.revision);
  CHECK(live.status(start + milliseconds(1200)).revision == later.revision);
  CHECK(live.map(start + milliseconds(1300)).revision == later.revision);
}

TEST_CASE("live map: the quick pass counts two levels") {
  const test::TempDir temp;
  const fs::path root = temp.path();
  // Each top folder: a folder with n - 1 - k entries and k files beside it.
  for (const auto& [name, n] :
       std::vector<std::pair<std::string, int>>{{"t10", 10}, {"t100", 100}, {"t1000", 1000}}) {
    const int beside = n / 2;
    for (int i = 0; i < beside; ++i) test::write_file(root / name / std::format("f{}", i), 1);
    for (int i = 0; i < n - 1 - beside; ++i) {
      test::write_file(root / name / "inner" / std::format("g{}", i), 1);
    }
  }
  test::write_file(root / "top-file", 1);
  const QuickCounts counts = quick_pass(root, kQuickPassBudget, {});
  CHECK(counts.top.at("t10") == 10);
  CHECK(counts.top.at("t100") == 100);
  CHECK(counts.top.at("t1000") == 1000);
  CHECK(counts.top.at("top-file") == 0);
  CHECK(counts.children.at("t1000").at("inner") == 499);
  CHECK(counts.names.size() == 4);

  // Before the walk lists the root, the items are the root listing of the quick pass.
  auto tracker = std::make_shared<LiveTracker>(nullptr);
  LiveMap live(tracker, std::nullopt);
  live.set_counts(std::make_shared<const QuickCounts>(counts));
  const api::ScanMap map = live.map(steady_clock::now());
  REQUIRE(map.cells.size() == 4);
  for (const api::LiveItem& item : map.cells) {
    CHECK((item.state == 0 && item.size == 0 && item.id >= kNewId));
  }
  CHECK(top_named(map, "t1000").count == 1000);
}

TEST_CASE("live map: a quick pass over its budget stops with what it has") {
  const test::TempDir temp;
  for (int i = 0; i < 50; ++i) test::write_file(temp.path() / std::format("d{}/f", i), 1);
  const QuickCounts counts = quick_pass(temp.path(), milliseconds(0), {});
  CHECK(counts.names.size() == 50);
  CHECK(std::ranges::all_of(counts.top, [](const auto& item) { return item.second <= 1; }));
}

// The tree of a real scan of `root`, as the server builds it.
tree::Tree scanned(const fs::path& root) {
  auto result = scan(root, ScanOptions{.threads = 2, .file_mode = true});
  REQUIRE(result);
  return tree_from_scan(std::move(*result));
}

struct LiveScan {
  std::shared_ptr<LiveTracker> tracker;
  std::optional<ScanResult> result;
  api::ScanMap map;
  api::ScanMap final_map;
  tree::Tree tree;
};

// Scans with a live tracker; the map after the walk and the final map after end().
LiveScan live_scan(const fs::path& root, std::shared_ptr<const store::Shape> shape) {
  LiveScan out{.tracker = std::make_shared<LiveTracker>(std::move(shape))};
  LiveMap live(out.tracker, std::nullopt);
  auto result =
      scan(root, ScanOptions{.threads = 2, .file_mode = true, .tracker = out.tracker.get()});
  REQUIRE(result);
  const auto now = steady_clock::now();
  out.map = live.map(now);
  out.tracker->end(*result);
  out.final_map = live.map(now + milliseconds(1));
  out.tree = tree_from_scan(std::move(*result));
  return out;
}

std::uint64_t size_in(const tree::Tree& tree, std::initializer_list<std::string_view> path) {
  tree::NodeRef node = tree::kRoot;
  for (const std::string_view name : path) node = test::find_child(tree, node, name);
  return tree.allocated(node);
}

TEST_CASE("live map: cells of the shape are matched by hash; a small folder is not split") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/b/c/g", 1000);
  test::write_file(root / "a/f", 3'000'000);
  test::write_file(root / "c", 1000);
  const Shaped shaped(scanned(root));
  const LiveScan run = live_scan(root, shaped.shape);
  const api::LiveItem& a = item_of(run.map, shaped.block("a"));
  const api::LiveItem& b = item_of(run.map, shaped.block("a/b"));
  CHECK(a.name == "a");
  CHECK(a.state == 2);
  CHECK(b.state == 2);
  // a/b is less than 1/150 of the root: not split, a/b/c has no cell and counts in a/b.
  CHECK(b.counted == size_in(run.tree, {"a", "b"}));
  CHECK(children(run.map, b.id).empty());
  CHECK(b.kind == 1);
  CHECK(item_of(run.map, shaped.block("a/f")).size == test::allocated_bytes(root / "a/f"));
  CHECK(item_of(run.map, shaped.block("c")).state == 2);
  CHECK(run.final_map.final);
  CHECK(item_of(run.final_map, shaped.block("a")).size == size_in(run.tree, {"a"}));
}

TEST_CASE("live map: a first scan without a shape has new ids and the children of listed folders") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/b/g", 20'000);
  test::write_file(root / "a/f.jpg", 9'000);
  const LiveScan run = live_scan(root, nullptr);
  CHECK_FALSE(run.map.before);
  const api::LiveItem& a = top_named(run.map, "a");
  CHECK(a.id >= kNewId);
  CHECK(a.state == 2);
  // Below the top, files of a first run are in the rest of their folder.
  const auto in_a = children(run.map, a.id);
  REQUIRE(in_a.size() == 2);
  CHECK(in_a[0].size == size_in(run.tree, {"a", "b"}));
  CHECK((in_a[0].kind == 1 && in_a[0].group == -1 && in_a[0].count == 1));
  CHECK((in_a[1].kind == 2 && in_a[1].state == 2 && in_a[1].count == 1));
  CHECK(in_a[1].counted >= 9'000);
  // Ids stay: the final answer has the same.
  CHECK(top_named(run.final_map, "a").id == a.id);
  CHECK(children(run.final_map, a.id)[0].id == in_a[0].id);
}

TEST_CASE("live map: a renamed folder is gone, the new one counts in the rest of its folder") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/old/big", 300'000);
  test::write_file(root / "a/small", 1000);
  const Shaped shaped(scanned(root));
  fs::rename(root / "a/old", root / "a/new");
  const LiveScan run = live_scan(root, shaped.shape);
  const api::LiveItem& a = item_of(run.map, shaped.block("a"));
  CHECK(find_item(run.map, shaped.block("a/old")) == nullptr);
  const auto in_a = children(run.map, a.id);
  REQUIRE(in_a.size() == 2);
  // The new folder has no cell: it is in the rest of a, which comes last.
  CHECK(in_a[0].id == shaped.block("a/small"));
  CHECK(in_a[1].id == rest_id(a.id));
  CHECK(in_a[1].size >= size_in(run.tree, {"a", "new"}));
}

// A small tree in the shape of `/`: Users/demo holds almost all bytes, in Library (Caches with
// four apps, Application Support, Containers, Logs), work (two projects) and dev; a few small
// system folders beside it.
void slash_tree(const fs::path& root) {
  const fs::path home = root / "Users" / "demo";
  for (const char* app : {"a", "b", "c", "d"}) {
    for (int i = 0; i < 3; ++i) {
      test::write_file(home / "Library/Caches" / app / std::format("blob{}", i), 60'000);
    }
  }
  for (const char* dir :
       {"Application Support/x", "Application Support/y", "Containers/z", "Logs/w"}) {
    test::write_file(home / "Library" / dir / "data", 90'000);
  }
  test::write_file(home / "Library/prefs.plist", 4000);
  for (const char* project : {"p1", "p2"}) {
    for (int i = 0; i < 4; ++i) {
      test::write_file(home / "work" / project / std::format("src/f{}.cpp", i), 40'000);
      test::write_file(home / "work" / project / std::format("build/o{}.o", i), 120'000);
    }
  }
  test::write_file(home / "dev/tool/bin", 300'000);
  test::write_file(home / ".zshrc", 100);
  test::write_file(root / "Users/Shared/readme", 100);
  test::write_file(root / "System/Library/kernel", 8000);
  test::write_file(root / "usr/bin/ls", 4000);
  test::write_file(root / "Applications/X.app/Contents/MacOS/x", 12'000);
}

TEST_CASE("live map: with a shape the cells follow the chain of a tree of /") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  slash_tree(root);
  const Shaped shaped(scanned(root));
  const LiveScan run = live_scan(root, shaped.shape);
  CHECK(run.tracker->cells() <= kMaxCells);
  CHECK(run.tracker->used() <= kMaxTracks);
  for (const api::ScanMap* map : {&run.map, &run.final_map}) {
    const auto users = shaped.block("Users");
    const auto home = shaped.block("Users/demo");
    CHECK(item_of(*map, home).parent == users);
    CHECK(item_of(*map, shaped.block("Users/demo/Library")).parent == home);
    const api::LiveItem& caches = item_of(*map, shaped.block("Users/demo/Library/Caches"));
    CHECK(caches.state == 2);
    CHECK(caches.counted == size_in(run.tree, {"Users", "demo", "Library", "Caches"}));
    CHECK(depth_of(*map, caches) == 4);
    CHECK(find_item(*map, shaped.block("Users/demo/work/p1/build")) != nullptr);
    // A small system folder is a cell, not split.
    CHECK(children(*map, shaped.block("System")).empty());
  }
}

TEST_CASE("live map: a first run splits the chain of a tree of / by its listings") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  slash_tree(root);
  const LiveScan run = live_scan(root, nullptr);
  CHECK(run.tracker->used() <= kMaxTracks);
  const api::LiveItem& users = top_named(run.map, "Users");
  int deepest = 0;
  std::size_t below_users = 0;
  for (const api::LiveItem& cell : run.map.cells) {
    if (cell.kind != 1) continue;
    deepest = std::max(deepest, depth_of(run.map, cell));
    const api::LiveItem* up = &cell;
    while (up->parent != 0) up = find_item(run.map, up->parent);
    if (up->id == users.id) ++below_users;
  }
  // Users/demo/Library/Caches/a is at depth 5; nothing deeper.
  CHECK(deepest == 5);
  CHECK(below_users > 15);
  // X.app is a chain link at depth 2: its Contents is a cell, MacOS of depth 4 too.
  const api::LiveItem& apps = top_named(run.map, "Applications");
  const auto in_apps = children(run.map, apps.id);
  REQUIRE(!in_apps.empty());
  CHECK(in_apps.front().kind == 1);
  for (const api::LiveItem& cell : run.map.cells) CHECK(cell.state == 2);
}

// Holds the worker that lists the folder of the name (asked or probed) until let go.
class HeldTracker final : public LiveTracker {
 public:
  HeldTracker(std::shared_ptr<const store::Shape> shape, std::string name)
      : LiveTracker(std::move(shape)), name_(std::move(name)) {}

  TrackAnswer ask(std::size_t worker, std::uint32_t key, const os::Entry& entry,
                  std::uint32_t dir) override {
    wait_if(key);
    const TrackAnswer answer = LiveTracker::ask(worker, key, entry, dir);
    if (entry.name == name_) held_.store(answer.track);
    return answer;
  }

  std::uint32_t split(std::size_t worker, std::uint32_t track, std::uint64_t files,
                      std::uint64_t dirs) override {
    wait_if(track);
    return LiveTracker::split(worker, track, files, dirs);
  }

  void let_go() {
    const std::lock_guard lock(mutex_);
    free_ = true;
    changed_.notify_all();
  }

 private:
  void wait_if(std::uint32_t track) {
    if (track != held_.load()) return;
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return free_; });
  }

  std::string name_;
  std::atomic<std::uint32_t> held_{kNoTrack};
  std::mutex mutex_;
  std::condition_variable changed_;
  bool free_ = false;
};

TEST_CASE("live map: a folder cell counts bytes before all of it is read", "[threads]") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  slash_tree(root);
  auto tracker = std::make_shared<HeldTracker>(nullptr, "p1");
  LiveMap live(tracker, std::nullopt);
  std::optional<ScanResult> result;
  std::thread walk([&] {
    auto scanned =
        scan(root, ScanOptions{.threads = 4, .file_mode = true, .tracker = tracker.get()});
    if (scanned) result = std::move(*scanned);
  });
  auto now = steady_clock::now();
  bool seen = false;
  for (int i = 0; i < 2000 && !seen; ++i) {
    now += milliseconds(600);
    const api::ScanMap map = live.map(now);
    const auto users = std::ranges::find(map.cells, "Users", &api::LiveItem::name);
    if (users != map.cells.end() && users->state == 1 && users->counted > 1'000'000) {
      seen = true;
      // The walk is held in work/p1: Users has counted the bytes of Library and dev.
      CHECK(users->size >= users->counted);
      break;
    }
    std::this_thread::sleep_for(milliseconds(2));
  }
  tracker->let_go();
  walk.join();
  CHECK(seen);
  REQUIRE(result);
}

TEST_CASE("live map: at most 40 top cells and 200 children, the rest in one cell") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  for (int i = 0; i < 59; ++i) test::write_file(root / std::format("d{:02}/f", i), 1000);
  for (int i = 0; i < 500; ++i) test::write_file(root / std::format("big/f{:03}", i), 100 + i);
  const Shaped shaped(scanned(root));
  for (const bool shape : {false, true}) {
    INFO(shape);
    const LiveScan run = live_scan(root, shape ? shaped.shape : nullptr);
    for (const api::ScanMap* map : {&run.map, &run.final_map}) {
      const auto top = tops(*map);
      REQUIRE(top.size() == kTopItems);
      CHECK(top.back().id == rest_id(0));
      const api::LiveItem& big = top.front();
      CHECK(big.name == "big");
      // With a shape the 200 largest files of big are cells; a first run keeps them in its rest.
      const auto in_big = children(*map, big.id);
      CHECK(in_big.size() <= (shape ? kChildItems : 1));
      CHECK(in_big.back().id == rest_id(big.id));
      std::uint64_t sum = 0;
      for (const api::LiveItem& child : in_big) sum += child.size;
      CHECK(sum <= size_in(run.tree, {"big"}));
    }
    std::uint64_t sum = 0;
    for (const api::LiveItem& item : tops(run.final_map)) sum += item.size;
    CHECK(sum <= run.tree.allocated(tree::kRoot));
  }
}

TEST_CASE("live map: a folder that holds the first link of a file has the size of the tree") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/f", 100'000);
  test::write_file(root / "b/g", 10);
  fs::create_hard_link(root / "a/f", root / "b/link");
  const LiveScan run = live_scan(root, nullptr);
  CHECK(run.final_map.final);
  for (const char* name : {"a", "b"}) {
    INFO(name);
    CHECK(top_named(run.final_map, name).size == size_in(run.tree, {name}));
  }
}

TEST_CASE("live map: a later top-level link loses its provisional size in the final map") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/file", 100'000);
  fs::create_hard_link(root / "a/file", root / "z");
  auto tracker = std::make_shared<LiveTracker>(nullptr);
  ScanProgress progress;
  auto result =
      scan(root, ScanOptions{.file_mode = true, .progress = &progress, .tracker = tracker.get()});
  REQUIRE(result);
  tracker->end(*result);
  const auto& files = tracker->listing(0).files;
  REQUIRE(files.size() == 1);
  CHECK(files.front().name == "z");
  CHECK(tracker->final_size(0, 0) == 0);
  CHECK(result->root().total.logical == 100'000);
  CHECK(progress.allocated.load() == result->root().total.allocated);
}

#if defined(__APPLE__)
TEST_CASE("live map: APFS clones keep their shares when one has two hard links") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  const auto source = root / "a";
  test::write_file(source, 1 << 20);
  if (!os::clone_at(AT_FDCWD, source.string(), AT_FDCWD, (root / "b").string()))
    SKIP("no clone support on test volume");
  fs::create_hard_link(source, root / "z");
  const auto bytes = test::allocated_bytes(source);
  const LiveScan run = live_scan(root, nullptr);
  CHECK(run.tree.logical(tree::kRoot) == (2 << 20));
  CHECK(size_in(run.tree, {"z"}) == 0);
  for (const char* name : {"a", "b"}) {
    INFO(name);
    CHECK(run.tree.has_hard_links(test::find_child(run.tree, tree::kRoot, name)) ==
          (std::string_view(name) == "a"));
    CHECK(size_in(run.tree, {name}) == bytes / 2);
    CHECK(top_named(run.final_map, name).size == bytes / 2);
  }
}
#endif

TEST_CASE("live map: the inner map of a read folder while the walk goes on", "[threads]") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  for (int i = 0; i < 1000; ++i) {
    test::write_file(root / std::format("a/{}/f{:04}.txt", i % 10, i), 100 + i * 10);
  }
  test::write_file(root / "b/x", 10);
  auto tracker = std::make_shared<HeldTracker>(nullptr, "b");
  LiveMap live(tracker, std::nullopt);
  std::optional<ScanResult> result;
  std::thread walk([&] {
    auto scanned =
        scan(root, ScanOptions{.threads = 4, .file_mode = true, .tracker = tracker.get()});
    if (scanned) result = std::move(*scanned);
  });
  auto now = steady_clock::now();
  std::optional<api::FolderMap> inner;
  std::int64_t b_id = 0;
  for (int i = 0; i < 1000 && !inner; ++i) {
    now += milliseconds(600);
    const api::ScanMap map = live.map(now);
    const auto a = std::ranges::find(map.cells, "a", &api::LiveItem::name);
    const auto b = std::ranges::find(map.cells, "b", &api::LiveItem::name);
    if (a == map.cells.end() || b == map.cells.end() || a->state != 2) {
      std::this_thread::sleep_for(milliseconds(5));
      continue;
    }
    b_id = b->id;
    CHECK(b->state != 2);
    auto answer = live.folder(a->id, 400, 300, now);
    REQUIRE(answer);
    inner = std::move(*answer);
  }
  const auto not_read = live.folder(b_id, 400, 300, now);
  tracker->let_go();
  walk.join();
  REQUIRE(inner);
  CHECK_FALSE(not_read);
  REQUIRE(result);
  const tree::Tree tree = tree_from_scan(std::move(*result));
  const auto a = test::find_child(tree, tree::kRoot, "a");
  const auto expected = query::treemap(
      tree, a, query::TreemapRequest{.width = 400, .height = 300, .min_px = 3, .max_rects = 4000});
  REQUIRE(inner->rects.size() == expected.rects.size());
  std::size_t files = 0;
  for (std::size_t i = 0; i < expected.rects.size(); ++i) {
    INFO(i);
    CHECK(inner->rects[i].kind == static_cast<std::uint8_t>(expected.rects[i].kind));
    CHECK(inner->rects[i].group == expected.rects[i].color);
    CHECK(inner->rects[i].box == expected.rects[i].box);
    files += inner->rects[i].kind == 0 ? 1 : 0;
  }
  CHECK(files > 100);
}

TEST_CASE("live map: a file with more links counts 0 while the walk runs, then as in the tree",
          "[threads][posix]") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/f", 1'000'000);
  test::write_file(root / "a/g", 20'000);
  test::write_file(root / "big", 800'000);
  test::write_file(root / "b/x", 10);
  // The first path has the size: a/f and big.
  fs::create_directories(root / "z");
  fs::create_hard_link(root / "a/f", root / "z/f-link");
  fs::create_hard_link(root / "big", root / "z/big-link");
  auto tracker = std::make_shared<HeldTracker>(nullptr, "b");
  LiveMap live(tracker, std::nullopt);
  std::optional<ScanResult> result;
  std::thread walk([&] {
    auto scanned =
        scan(root, ScanOptions{.threads = 4, .file_mode = true, .tracker = tracker.get()});
    if (scanned) result = std::move(*scanned);
  });
  auto now = steady_clock::now();
  std::optional<api::ScanMap> during;
  std::optional<api::FolderMap> inner;
  for (int i = 0; i < 1000 && !inner; ++i) {
    now += milliseconds(600);
    api::ScanMap map = live.map(now);
    const auto a = std::ranges::find(map.cells, "a", &api::LiveItem::name);
    if (a == map.cells.end() || a->state != 2) {
      std::this_thread::sleep_for(milliseconds(5));
      continue;
    }
    auto answer = live.folder(a->id, 400, 300, now);
    REQUIRE(answer);
    inner = std::move(*answer);
    during = std::move(map);
  }
  tracker->let_go();
  walk.join();
  REQUIRE(inner);
  REQUIRE(result);
  CHECK(top_named(*during, "big").size == 0);
  // The inner map of a: the link a/f has size 0 there, so only g is a block.
  CHECK(std::ranges::count(inner->rects, std::uint8_t{0}, &api::FolderRect::kind) == 1);

  tracker->end(*result);
  const api::ScanMap final_map = live.map(now + milliseconds(600));
  const tree::Tree tree = tree_from_scan(std::move(*result));
  REQUIRE(final_map.final);
  CHECK(top_named(final_map, "big").size == size_in(tree, {"big"}));
  CHECK(size_in(tree, {"big"}) > 0);
  CHECK(top_named(final_map, "a").size == size_in(tree, {"a"}));
  // The links in z count 0 in the tree: its rest has the size of z.
  const api::LiveItem& z = top_named(final_map, "z");
  const auto in_z = children(final_map, z.id);
  REQUIRE(in_z.size() == 1);
  CHECK(in_z[0].size == size_in(tree, {"z"}));
}

// The walk by hand, one worker: the root lists the folder `a`, which holds `folders` folders of
// `files` files each; all of it is read and the log stays open.
struct HandWalk {
  std::shared_ptr<LiveTracker> tracker = std::make_shared<LiveTracker>(nullptr);
  std::vector<FileRecord> records;
  std::string names = "f.txt";

  HandWalk(std::uint32_t folders, std::uint32_t files) {
    tracker->begin(1);
    TrackCounters& counters = tracker->counters();
    RecordLog& log = tracker->records();
    counters.submitted(0, 0);
    const std::uint32_t a = tracker->ask(0, 0, dir_entry("a"), 1).track;
    REQUIRE(a != kNoTrack);
    counters.submitted(0, a);
    tracker->listed(0, 0);
    records.resize(std::size_t{folders} * files);
    for (std::size_t i = 0; i < records.size(); ++i) {
      records[i] = {.allocated = 4096 * (1 + i % 50),
                    .parent = 2 + static_cast<std::uint32_t>(i / files)};
    }
    log.file_chunk(0, 0, records.data(), records.size(), names.c_str());
    for (std::uint32_t k = 0; k < folders; ++k) {
      log.add_dir(0, {.id = 2 + k,
                      .parent = 1,
                      .track = a,
                      .files = files,
                      .first_file = std::uint64_t{k} * files,
                      .allocated = 4096});
    }
    log.add_dir(0, {.id = 1, .parent = 0, .track = a, .allocated = 4096});
    tracker->read_as(a, 1, 1 + folders);
    counters.finished(0, a, true);
    log.add_dir(0, {.id = 0, .parent = kNoParent, .track = 0});
    tracker->read_as(0, 0, 1);
    counters.finished(0, 0, true);
  }
};

TEST_CASE("live map: an inner map past the entry cap is refused as too large") {
  // 1 + 1,000 + 1,000 x 200 entries: past 200,000.
  const HandWalk large(1000, 200);
  LiveMap live(large.tracker, std::nullopt);
  const auto now = steady_clock::now();
  const std::int64_t id = top_named(live.map(now), "a").id;
  const auto answer = live.folder(id, 400, 300, now);
  REQUIRE_FALSE(answer);
  CHECK(answer.error() == api::FolderRefusal::too_large);
}

TEST_CASE("live map: the largest inner map allowed, and busy past 4 at a time", "[threads]") {
  // 1 + 999 + 999 x 199 = 199,801 entries.
  const HandWalk walk(999, 199);
  LiveMap live(walk.tracker, std::nullopt);
  const auto now = steady_clock::now();
  const std::int64_t id = top_named(live.map(now), "a").id;
  const auto start = steady_clock::now();
  const auto answer = live.folder(id, 1280, 800, now);
  [[maybe_unused]] const auto took = steady_clock::now() - start;
  REQUIRE(answer);
  CHECK(answer->rects.size() > 1000);
#if !defined(MAIOR_TEST_SANITIZED)
  CHECK(took < milliseconds(500));
#endif
  // Five at once: one finds every slot taken and does not wait.
  bool busy = false;
  for (int round = 0; round < 20 && !busy; ++round) {
    std::atomic<int> ready{0};
    std::atomic<int> refused{0};
    std::vector<std::thread> askers;
    for (int i = 0; i < 5; ++i) {
      askers.emplace_back([&] {
        ++ready;
        while (ready.load() < 5) std::this_thread::yield();
        const auto got = live.folder(id, 1280, 800, now);
        if (!got && got.error() == api::FolderRefusal::busy) ++refused;
      });
    }
    for (std::thread& asker : askers) asker.join();
    busy = refused.load() > 0;
  }
  CHECK(busy);
}

TEST_CASE("live map: a snapshot of 8,192 tracks at 8 workers takes at most 5 ms") {
  auto tracker = std::make_shared<LiveTracker>(nullptr);
  tracker->begin(8);
  TrackCounters& counters = tracker->counters();
  counters.submitted(0, 0);
  std::vector<std::string> names;
  for (int i = 0; i < 91; ++i) names.push_back(std::format("d{}", i));
  std::vector<std::uint32_t> top;
  for (const std::string& name : names) {
    const TrackAnswer answer = tracker->ask(0, 0, dir_entry(name), 0);
    counters.submitted(0, answer.track);
    top.push_back(answer.track);
  }
  tracker->listed(0, 0);
  counters.finished(0, 0, true);
  std::vector<std::uint32_t> all;
  for (std::size_t t = 0; t < top.size(); ++t) {
    const std::size_t worker = t % 8;
    for (const std::string& name : names) {
      const TrackAnswer answer = tracker->ask(worker, top[t], dir_entry(name), 0);
      if (answer.track == kNoTrack) continue;
      counters.submitted(worker, answer.track);
      all.push_back(answer.track);
    }
    tracker->listed(worker, top[t]);
    counters.finished(worker, top[t], true);
  }
  REQUIRE(tracker->used() == kMaxTracks);
  LiveMap live(tracker, std::nullopt);
  std::vector<double> times;
  for (int i = 0; i < 100; ++i) {
    for (std::size_t k = 0; k < all.size(); k += 7) counters.add_bytes(k % 8, all[k], 4096);
    const auto at = steady_clock::time_point(milliseconds(600 * (i + 1)));
    const auto start = steady_clock::now();
    const api::ScanMap map = live.map(at);
    times.push_back(std::chrono::duration<double, std::milli>(steady_clock::now() - start).count());
    REQUIRE(tops(map).size() == kTopItems);
  }
  std::ranges::sort(times);
  const double median = times[times.size() / 2];
  INFO(std::format("median {:.2f} ms, worst {:.2f} ms", median, times.back()));
#if defined(NDEBUG) && !defined(MAIOR_TEST_SANITIZED)
  CHECK(median <= 5);
#endif
  SUCCEED();
}

// A scan that plays the start of a walk on the tracker, then waits until released or stopped.
class HeldWalk {
 public:
  ScanFunction scanner() {
    return [this](const std::string&, ScanProgress& progress,
                  std::stop_token stop) -> std::expected<ScanOutcome, std::string> {
      if (progress.tracker != nullptr) {
        progress.tracker->begin(1);
        progress.tracker->counters().submitted(0, 0);
      }
      std::unique_lock lock(mutex_);
      inside_ = true;
      changed_.notify_all();
      changed_.wait(lock, stop, [this] { return !held_; });
      inside_ = false;
      if (stop.stop_requested()) return std::unexpected("stopped");
      return ScanOutcome{.tree = test::sample_tree()};
    };
  }
  void hold() {
    const std::lock_guard lock(mutex_);
    held_ = true;
  }
  void let_go() {
    const std::lock_guard lock(mutex_);
    held_ = false;
    changed_.notify_all();
  }
  void wait_inside() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return inside_; });
  }

 private:
  std::mutex mutex_;
  std::condition_variable_any changed_;
  bool held_ = false;
  bool inside_ = false;
};

api::Response call(Service& server, const std::string& method, const std::string& path,
                   std::vector<std::pair<std::string, std::string>> params = {}) {
  const api::Api api(server, {.token = "abc", .port = 1234}, {});
  return api.handle({.method = method,
                     .path = "/api/v1/" + path,
                     .params = std::move(params),
                     .host = "localhost:1234",
                     .token = "abc"});
}

JsonValue status_of(Service& server) { return test::json(call(server, "GET", "status")); }

double number(const JsonValue& value) {
  REQUIRE(value.number() != nullptr);
  return value.number()->value;
}

// A first scan whose shape is saved, then a server that starts with it.
struct WithShape {
  test::TempDir temp;
  CacheOptions cache{.file = temp.path() / "cache" / "key.shape", .key = 42};
  HeldWalk walk;
  std::optional<Service> server;

  WithShape() {
    {
      Service first("/r", walk.scanner(), nullptr, nullptr, {}, {}, {}, cache);
      REQUIRE(first.start_rescan() == api::RescanStart::started);
      first.wait_until_idle();
    }
    walk.hold();
    server.emplace("/r", walk.scanner(), nullptr, nullptr, std::nullopt, EstimateSources{},
                   std::nullopt, cache);
    REQUIRE(server->start_rescan() == api::RescanStart::started);
    walk.wait_inside();
  }
};

TEST_CASE("live map during the first scan with a shape, gone with the first tree", "[threads]") {
  WithShape env;
  Service& server = *env.server;
  const JsonValue status = status_of(server);
  const JsonValue* map = status.find("scanning")->find("map");
  REQUIRE(map->find("revision") != nullptr);
  CHECK(number(*map->find("revision")) >= 1);
  CHECK(*map->find("final")->boolean() == false);
  const auto answer = call(server, "GET", "scan/map");
  REQUIRE(answer.status == 200);
  const JsonValue body = test::json(answer);
  CHECK(body.find("total")->is_null());
  const auto& items = *body.find("cells")->array();
  REQUIRE(!items.empty());
  for (const JsonValue& item : items) {
    for (const char* key : {"id", "parent", "kind", "size", "counted", "state", "count", "group"}) {
      CHECK(item.find(key)->number() != nullptr);
    }
    CHECK(item.find("children") == nullptr);
    CHECK(item.find("rects") == nullptr);
  }
  // An id of the live map is no node, and a folder that is not read has no inner map.
  const auto node = call(server, "GET", "node", {{"id", "1"}});
  const auto unknown = call(server, "GET", "node", {{"id", "4000000"}});
  CHECK(node.status == unknown.status);
  CHECK(test::error_code(node) == test::error_code(unknown));
  const std::string id = std::format("{}", number(*items.front().find("id")));
  CHECK(test::error_code(call(server, "GET", "scan/folder",
                              {{"id", id}, {"w", "10"}, {"h", "10"}})) == "not_read");
  CHECK(call(server, "GET", "scan/folder", {{"id", id}}).status == 400);

  env.walk.let_go();
  server.wait_until_idle();
  REQUIRE(server.ready());
  CHECK(test::error_code(call(server, "GET", "scan/map")) == "no_scan_map");
  CHECK(test::error_code(call(server, "GET", "scan/folder",
                              {{"id", id}, {"w", "10"}, {"h", "10"}})) == "no_scan_map");
  CHECK(status_of(server).find("scanning")->is_null());
}

TEST_CASE("live map: a stopped first scan ends it and keeps the shape", "[threads]") {
  WithShape env;
  Service& server = *env.server;
  CHECK(server.cancel_scan());
  server.wait_until_idle();
  CHECK(test::error_code(call(server, "GET", "scan/map")) == "no_scan_map");
  const JsonValue status = status_of(server);
  CHECK(status.find("shape")->find("finished_unix_ms") != nullptr);
  CHECK(status.find("scanning")->is_null());
}

TEST_CASE("live map: a first run without a shape has one too", "[threads]") {
  HeldWalk walk;
  walk.hold();
  Service server("/r", walk.scanner(), nullptr, nullptr);
  REQUIRE(server.start_rescan() == api::RescanStart::started);
  walk.wait_inside();
  CHECK(number(*status_of(server).find("scanning")->find("map")->find("revision")) >= 1);
  CHECK(call(server, "GET", "scan/map").status == 200);
  walk.let_go();
  server.wait_until_idle();
}

TEST_CASE("live map: a rescan has one, and delete is off while it runs", "[threads]") {
  const test::TempDir temp;
  HeldWalk walk;
  auto confirmation = std::make_shared<test::FakeConfirmation>(removal::Answer::keep);
  Service server("/r", walk.scanner(), nullptr, nullptr,
                 DeleteOptions{.confirmation = confirmation,
                               .home = temp.path().generic_string(),
                               .set_file = temp.path() / "set.json"});
  REQUIRE(server.start_rescan() == api::RescanStart::started);
  server.wait_until_idle();
  REQUIRE(server.ready());
  const auto scan_id = server.ready()->id;
  CHECK(*status_of(server).find("delete_enabled")->boolean());

  walk.hold();
  REQUIRE(server.start_rescan() == api::RescanStart::started);
  // At once, before the scan thread has made its live map.
  CHECK(*status_of(server).find("delete_enabled")->boolean() == false);
  walk.wait_inside();
  const JsonValue status = status_of(server);
  CHECK(number(*status.find("scanning")->find("map")->find("revision")) >= 1);
  CHECK(*status.find("delete_enabled")->boolean() == false);
  // The items of the tree before, with their old sizes, before the walk lists the root.
  const JsonValue body = test::json(call(server, "GET", "scan/map"));
  const auto& items = *body.find("cells")->array();
  REQUIRE(!items.empty());
  const tree::Tree& before = *server.ready()->tree;
  CHECK(number(*items.front().find("size")) ==
        before.allocated(*before.children(tree::kRoot).begin()));
  const auto a = test::find_child(before, tree::kRoot, "a");
  const auto refused = server.add_to_set(scan_id, a, server.status().set->revision);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().error == api::DeleteError::scan_running);
  CHECK_FALSE(server.clear_set(server.status().set->revision));

  walk.let_go();
  server.wait_until_idle();
  CHECK(*status_of(server).find("delete_enabled")->boolean());
  CHECK(server.clear_set(server.status().set->revision));
}

// One image for both: attaching one takes a while.
TEST_CASE("a mount point: the quick pass does not enter it, the walk tracks it with --cross",
          "[macos][threads]") {
  MAIOR_ONLY_MACOS();
  const test::TempDir work;
  const fs::path root = fs::canonical(work.path()) / "tree";
  const fs::path mnt = root / "mnt";
  fs::create_directories(mnt);
  test::write_file(root / "a/f", 20'000);
  const auto attached = test::MountedImage::attach(work.path() / "img.dmg", mnt);
  if (!attached) SKIP("hdiutil could not create or attach a disk image");
  const test::MountedImage mounted(*attached);
  test::write_file(mnt / "inside/g", 300'000);

  const QuickCounts counts = quick_pass(root, kQuickPassBudget, {});
  CHECK(counts.names == std::vector<std::string>{"a"});
  CHECK_FALSE(counts.children.contains("mnt"));

  const CrossPlan plan = plan_crossings(root, std::vector<std::string>{"mnt"});
  REQUIRE(plan.warnings.empty());
  auto tracker = std::make_shared<LiveTracker>(nullptr);
  LiveMap live(tracker, std::nullopt);
  auto result = scan(
      root, ScanOptions{.threads = 2, .file_mode = true, .cross = &plan, .tracker = tracker.get()});
  REQUIRE(result);
  const auto now = steady_clock::now();
  const api::ScanMap during = live.map(now);
  tracker->end(*result);
  const api::ScanMap final_map = live.map(now + milliseconds(600));
  const tree::Tree tree = tree_from_scan(std::move(*result));
  const api::LiveItem& mounted_cell = top_named(during, "mnt");
  CHECK(mounted_cell.state == 2);
  CHECK(mounted_cell.counted == size_in(tree, {"mnt"}));
  const auto in_mnt = children(during, mounted_cell.id);
  REQUIRE(!in_mnt.empty());
  CHECK(in_mnt.front().size == size_in(tree, {"mnt", "inside"}));
  // The top cells add up to the root.
  std::uint64_t sum = 0;
  for (const api::LiveItem& item : tops(final_map)) sum += item.size;
  CHECK(sum == tree.allocated(tree::kRoot));
}

// The first scan of a server starts as a rescan does; its guided pass must still run.
TEST_CASE("the guided pass names the shape during the first scan of a server", "[threads]") {
  const test::TempDir temp;
  const fs::path root = fs::canonical(temp.path());
  test::write_file(root / "a/b/g", 20'000);
  test::write_file(root / "c/f", 50'000);
  const CacheOptions cache{.file = root / ".cache" / "key.shape", .key = 7};
  test::HeldScans scans;
  {
    Service first(root.generic_string(), scans.scanner(), nullptr, nullptr, {}, {}, {}, cache);
    REQUIRE(first.start_rescan() == api::RescanStart::started);
    first.wait_until_idle();
  }
  scans.hold();
  Service server(root.generic_string(), scans.scanner(), nullptr, nullptr, {}, {}, {}, cache);
  REQUIRE(server.start_rescan() == api::RescanStart::started);
  const auto named = [&] {
    const auto status = server.status();
    return status.shape && status.shape->named;
  };
  for (int i = 0; i < 500 && !named(); ++i) std::this_thread::sleep_for(milliseconds(10));
  REQUIRE(named());
  const auto map = server.shape_map(800, 600, 1, 1);
  REQUIRE(map);
  CHECK(std::ranges::any_of(map->labels, [](const auto& label) { return label.second == "a"; }));
  scans.let_go();
  server.wait_until_idle();
}

}  // namespace
}  // namespace maior::server
