#include "scan/track.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "scan/scan.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior {
namespace {

namespace fs = std::filesystem;

// Splits the root and the top folders, as the server does in a first run without probes, and
// notes what the walk asked.
class TopTwo final : public Tracker {
 public:
  explicit TopTwo(std::uint32_t tracks = 8192)
      : Tracker(tracks), parents_(tracks, kNoTrack), paths_(tracks) {}

  TrackAnswer ask(std::size_t, std::uint32_t key, const os::Entry& entry, std::uint32_t) override {
    const std::lock_guard lock(mutex_);
    std::string path = key == 0 ? "" : paths_[key] + "/";
    path.append(entry.name);
    asked_.insert(path);
    if (entry.kind != os::Kind::dir || next_ == tracks()) return {};
    const std::uint32_t track = next_++;
    parents_[track] = key;
    paths_[track] = std::move(path);
    return {.track = track, .key = key == 0 ? track : kNoTrack};
  }

  [[nodiscard]] std::set<std::string> asked() const {
    const std::lock_guard lock(mutex_);
    return asked_;
  }
  [[nodiscard]] std::string path(std::uint32_t track) const {
    const std::lock_guard lock(mutex_);
    return paths_[track];
  }
  // The tracks given out so far and the parent of each.
  [[nodiscard]] std::vector<std::uint32_t> parents() const {
    const std::lock_guard lock(mutex_);
    return {parents_.begin(), parents_.begin() + next_};
  }

 private:
  mutable std::mutex mutex_;
  std::uint32_t next_ = 1;
  std::vector<std::uint32_t> parents_;
  std::vector<std::string> paths_;
  std::set<std::string> asked_;
};

struct Rolled {
  bool done = false;
  bool listed = false;
  std::uint64_t below = 0;
};

// Each track with the tracks below it; the structure is read after the sample, so a folder seen
// finished has all its children in it.
std::vector<Rolled> roll(const TopTwo& tracker) {
  std::vector<TrackSample> samples(tracker.tracks());
  if (!tracker.sample(samples)) return {};
  const std::vector<std::uint32_t> parents = tracker.parents();
  std::vector<Rolled> out(parents.size());
  for (std::size_t t = 0; t < parents.size(); ++t) {
    out[t] = {.done = samples[t].done(), .listed = samples[t].listed, .below = samples[t].bytes};
  }
  for (std::size_t t = parents.size(); t-- > 1;) {
    Rolled& parent = out[parents[t]];
    parent.below += out[t].below;
    parent.done = parent.done && out[t].done;
  }
  return out;
}

// 20 x 20 x 25 folders in three levels and two in each folder of the third: 30,420 folders, a
// small file in every fourth folder of the fourth level. No hard links.
struct WideTree {
  test::TempDir dir;

  WideTree() {
    for (int a = 0; a < 20; ++a) {
      for (int b = 0; b < 20; ++b) {
        for (int c = 0; c < 25; ++c) {
          for (int d = 0; d < 2; ++d) {
            const fs::path fourth = dir.path() / std::format("a{}/b{}/c{}/d{}", a, b, c, d);
            fs::create_directories(fourth);
            if ((c + d) % 4 == 0) test::write_file(fourth / "f", 100 + c);
          }
        }
      }
    }
  }
};

// The sizes of the files and folders the log has below a tracked folder, while the walk runs;
// nullopt once the walk closed it. No assertions here: it runs beside the walk.
std::optional<std::uint64_t> logged_below(const Tracker& tracker, std::uint32_t track,
                                          const std::vector<std::uint32_t>& parents) {
  std::set<std::uint32_t> tracks{track};
  for (std::uint32_t t = 1; t < parents.size(); ++t) {
    if (parents[t] == track) tracks.insert(t);
  }
  std::uint64_t sum = 0;
  const RecordLog* log = tracker.log();
  if (log == nullptr) return std::nullopt;
  const bool open = log->read([&](const RecordLog& records) {
    for (const std::uint32_t t : tracks) {
      records.dirs_of(t, [&](std::size_t worker, const LoggedDir& dir) {
        sum += dir.track == t ? dir.allocated : 1'000'000'000;
        const bool whole =
            records.files(worker, dir, [&](const FileRecord& file, std::string_view name) {
              sum += name == "f" ? file.allocated : 1'000'000'000;
            });
        if (!whole) sum += 1'000'000'000;
        return true;
      });
    }
  });
  if (!open) return std::nullopt;
  return sum;
}

// Splits the folders named in `split` (and the root); every other folder it tracks may split by
// its listing, which it does for a chain link (a folder, at most 4 entries).
class Named final : public Tracker {
 public:
  explicit Named(std::set<std::string> split)
      : Tracker(64), split_(std::move(split)), paths_(64), parents_(64, kNoTrack) {}

  TrackAnswer ask(std::size_t, std::uint32_t key, const os::Entry& entry, std::uint32_t) override {
    const std::lock_guard lock(mutex_);
    std::string path = key == 0 ? "" : paths_[key] + "/";
    path.append(entry.name);
    asked_.insert(path);
    if (entry.kind != os::Kind::dir) return {};
    const std::uint32_t track = next_++;
    parents_[track] = key;
    paths_[track] = path;
    if (split_.contains(path)) return {.track = track, .key = track};
    return {.track = track, .probe = true};
  }

  std::uint32_t split(std::size_t, std::uint32_t track, std::uint64_t files,
                      std::uint64_t dirs) override {
    const std::lock_guard lock(mutex_);
    if (dirs == 0 || files + dirs > 4) return kNoTrack;
    split_.insert(paths_[track]);
    return track;
  }

  [[nodiscard]] std::set<std::string> asked() const {
    const std::lock_guard lock(mutex_);
    return asked_;
  }
  [[nodiscard]] std::set<std::string> split_paths() const {
    const std::lock_guard lock(mutex_);
    return split_;
  }
  [[nodiscard]] std::vector<std::uint32_t> parents() const {
    const std::lock_guard lock(mutex_);
    return {parents_.begin(), parents_.begin() + next_};
  }
  [[nodiscard]] std::string path(std::uint32_t track) const {
    const std::lock_guard lock(mutex_);
    return paths_[track];
  }

 private:
  mutable std::mutex mutex_;
  std::set<std::string> split_;
  std::uint32_t next_ = 1;
  std::vector<std::string> paths_;
  std::vector<std::uint32_t> parents_;
  std::set<std::string> asked_;
};

TEST_CASE("track: the walk asks only about the entries of split folders") {
  const test::TempDir dir;
  fs::create_directories(dir.path() / "a" / "b" / "c");
  fs::create_directories(dir.path() / "d");
  test::write_file(dir.path() / "a" / "f", 10);
  test::write_file(dir.path() / "a" / "b" / "g", 10);
  test::write_file(dir.path() / "a" / "b" / "c" / "h", 10);
  test::write_file(dir.path() / "d" / "i", 10);
  test::write_file(dir.path() / "d" / "j", 10);
  test::write_file(dir.path() / "d" / "k", 10);
  test::write_file(dir.path() / "d" / "l", 10);
  // b holds back c, then does not split: it has more files than a chain link.
  for (int i = 0; i < 4; ++i) test::write_file(dir.path() / "a" / "b" / std::format("m{}", i), 1);
  Named tracker({"a"});
  const auto result = scan(dir.path(), ScanOptions{.threads = 4, .tracker = &tracker});
  REQUIRE(result);
  CHECK(tracker.asked() == std::set<std::string>{"a", "d", "a/b", "a/f"});
  CHECK(tracker.split_paths() == std::set<std::string>{"a"});
}

TEST_CASE("track: a probed folder splits by its listing, and its counters are whole", "[threads]") {
  const test::TempDir dir;
  test::write_file(dir.path() / "u" / "n" / "x" / "f", 1000);
  test::write_file(dir.path() / "u" / "n" / "y" / "g", 3000);
  test::write_file(dir.path() / "u" / "n" / "y" / "deep" / "h", 5000);
  Named tracker({});
  const auto result = scan(dir.path(), ScanOptions{.threads = 4, .tracker = &tracker});
  REQUIRE(result);
  CHECK(tracker.split_paths() == std::set<std::string>{"u", "u/n", "u/n/y"});
  CHECK(tracker.asked().contains("u/n/x"));
  CHECK(tracker.asked().contains("u/n/y/deep"));
  std::vector<TrackSample> samples(tracker.tracks());
  REQUIRE(tracker.sample(samples));
  const std::vector<std::uint32_t> parents = tracker.parents();
  std::vector<std::uint64_t> below(parents.size());
  std::vector<bool> done(parents.size());
  for (std::size_t t = 0; t < parents.size(); ++t) {
    below[t] = samples[t].bytes;
    done[t] = samples[t].done();
  }
  for (std::size_t t = parents.size(); t-- > 1;) {
    below[parents[t]] += below[t];
    done[parents[t]] = done[parents[t]] && done[t];
  }
  for (std::uint32_t t = 0; t < parents.size(); ++t) {
    INFO(tracker.path(t));
    CHECK(done[t]);
    CHECK(below[t] == result->dirs[tracker.dir_of(t)].total.allocated);
  }
  CHECK(tracker.entries_of(0) == 1);
}

// One tree for "Done means whole", "Counters at the end", "Read below a done folder" and the
// thread check (the reader runs beside the workers under ThreadSanitizer): making 30,000 folders
// takes seconds.
TEST_CASE("track: a folder reads as done only when all of it is read, and its records are whole",
          "[threads]") {
  const WideTree tree;
  TopTwo tracker;
  constexpr std::uint64_t kUnseen = ~std::uint64_t{0};
  std::vector<std::uint64_t> first(tracker.tracks(), kUnseen);
  std::vector<std::uint64_t> logged(tracker.tracks(), kUnseen);
  std::vector<bool> changed(tracker.tracks(), false);
  std::size_t samples = 0;
  std::atomic<bool> running{true};
  std::thread reader([&] {
    while (running.load()) {
      const std::vector<Rolled> rolled = roll(tracker);
      if (rolled.empty()) continue;
      ++samples;
      const std::vector<std::uint32_t> parents = tracker.parents();
      for (std::uint32_t t = 1; t < rolled.size(); ++t) {
        if (!rolled[t].done) continue;
        if (first[t] == kUnseen) {
          const auto below = logged_below(tracker, t, parents);
          if (!below) continue;
          first[t] = rolled[t].below;
          logged[t] = *below;
        }
        if (first[t] != rolled[t].below) changed[t] = true;
      }
    }
  });
  const auto result =
      scan(tree.dir.path(), ScanOptions{.threads = 8, .file_mode = true, .tracker = &tracker});
  running = false;
  reader.join();
  REQUIRE(result);
  const std::vector<std::uint32_t> parents = tracker.parents();
  REQUIRE(parents.size() == 1 + 20 + 400);
  std::size_t seen = 0;
  std::size_t wrong = 0;
  for (std::uint32_t t = 1; t < parents.size(); ++t) {
    if (first[t] == kUnseen) continue;
    ++seen;
    const std::uint64_t total = result->dirs[tracker.dir_of(t)].total.allocated;
    const bool right = first[t] == total && logged[t] == total && !changed[t];
    if (!right && wrong++ < 5) FAIL_CHECK(tracker.path(t));
  }
  INFO(std::format("{} samples, {} tracks seen done", samples, seen));
  CHECK(wrong == 0);
  CHECK(samples > 1);

  // The end: every track done and listed, with the total of the result; the log is closed.
  const std::vector<Rolled> rolled = roll(tracker);
  CHECK_FALSE(tracker.log()->read([](const RecordLog&) {}));
  CHECK(tracker.totals().empty());
  tracker.end(*result);
  wrong = 0;
  for (std::uint32_t t = 0; t < parents.size(); ++t) {
    const std::uint64_t total = result->dirs[tracker.dir_of(t)].total.allocated;
    const bool right = rolled[t].done && rolled[t].listed && rolled[t].below == total &&
                       tracker.totals()[t] == total;
    if (!right && wrong++ < 5) FAIL_CHECK(tracker.path(t));
  }
  CHECK(wrong == 0);

  const auto without = scan(tree.dir.path(), ScanOptions{.threads = 8, .file_mode = true});
  REQUIRE(without);
  CHECK(without->root().total == result->root().total);
  CHECK(without->dirs.size() == result->dirs.size());
  CHECK(without->file_count() == result->file_count());
}

TEST_CASE("track: a full log reads no record past its chunks and fails the read") {
  RecordLog log(1, 4);
  std::array<FileRecord, 2> records{};
  const char names[] = "a\0b";
  records[1].name_offset = 2;
  log.file_chunk(0, 0, records.data(), records.size(), names);
  // Five files of which the log has a chunk for two: the chunk of the rest was dropped.
  log.add_dir(0, {.id = 1, .parent = 0, .track = 2, .files = 5, .first_file = 0});
  log.add_dir(0, {.id = 2, .parent = 1, .track = 2, .files = 2, .first_file = 0});
  std::vector<std::uint32_t> seen;
  std::vector<bool> whole;
  const bool read = log.read([&](const RecordLog& reader) {
    reader.dirs_of(2, [&](std::size_t worker, const LoggedDir& dir) {
      seen.push_back(dir.id);
      std::size_t files = 0;
      whole.push_back(
          reader.files(worker, dir, [&](const FileRecord&, std::string_view) { ++files; }));
      CHECK(files <= 2);
      return true;
    });
  });
  CHECK(read);
  CHECK(seen == std::vector<std::uint32_t>{2, 1});
  CHECK(whole == std::vector<bool>{true, false});
  CHECK(log.read([](const RecordLog&) {}));

  // Full while a reader runs: that read fails.
  const bool during = log.read([&](const RecordLog&) {
    for (int i = 0; i <= 16 * 1024; ++i) log.file_chunk(0, 2, records.data(), 0, names);
  });
  CHECK_FALSE(during);
  CHECK_FALSE(log.read([](const RecordLog&) {}));
}

TEST_CASE("track: folders beyond the cap count in the folder above") {
  const test::TempDir dir;
  for (int a = 0; a < 3; ++a) {
    for (int b = 0; b < 3; ++b) {
      test::write_file(dir.path() / std::format("a{}/b{}/f", a, b), 1000);
    }
  }
  TopTwo tracker(6);
  const auto result = scan(dir.path(), ScanOptions{.threads = 4, .tracker = &tracker});
  REQUIRE(result);
  const std::vector<Rolled> rolled = roll(tracker);
  REQUIRE(rolled.size() == 6);
  CHECK(rolled[0].done);
  CHECK(rolled[0].below == result->root().total.allocated);
  for (std::uint32_t t = 1; t < rolled.size(); ++t) {
    CHECK(rolled[t].done);
    CHECK(rolled[t].below == result->dirs[tracker.dir_of(t)].total.allocated);
  }
}

// Splits every folder, gives the claims of `claims` (a claim from the path for the others with
// `every`, else none) and notes the order in which the listings of the folders below the root are
// read.
class Claims final : public Tracker {
 public:
  explicit Claims(std::map<std::string, std::uint64_t> claims, bool every = false)
      : Tracker(512), claims_(std::move(claims)), every_(every), paths_(512) {}

  TrackAnswer ask(std::size_t, std::uint32_t key, const os::Entry& entry, std::uint32_t) override {
    if (entry.kind != os::Kind::dir) return {};
    const std::lock_guard lock(mutex_);
    const std::uint32_t track = next_++;
    paths_[track] =
        key == 0 ? std::string(entry.name) : paths_[key] + "/" + std::string(entry.name);
    const auto found = claims_.find(paths_[track]);
    std::uint64_t claim = found == claims_.end() ? 0 : found->second;
    if (found == claims_.end() && every_)
      claim = std::hash<std::string>{}(paths_[track]) % 1000 + 1;
    return {.track = track, .key = track, .claim = claim};
  }

  void listed(std::size_t, std::uint32_t key) override {
    const std::lock_guard lock(mutex_);
    if (key != 0) order_.push_back(paths_[key]);
  }

  [[nodiscard]] std::vector<std::string> order() const {
    const std::lock_guard lock(mutex_);
    return order_;
  }

 private:
  mutable std::mutex mutex_;
  std::map<std::string, std::uint64_t> claims_;
  bool every_ = false;
  std::uint32_t next_ = 1;
  std::vector<std::string> paths_;
  std::vector<std::string> order_;
};

TEST_CASE("track: one worker reads the folders of a split folder largest claim first") {
  const test::TempDir dir;
  for (const char* name : {"a", "b", "c", "d", "e"}) fs::create_directories(dir.path() / name);
  Claims plain({});
  REQUIRE(scan(dir.path(), ScanOptions{.threads = 1, .tracker = &plain}));
  REQUIRE(plain.order().size() == 5);
  std::vector<std::string> expected{"b", "c", "a"};
  std::ranges::copy_if(plain.order(), std::back_inserter(expected),
                       [](const std::string& path) { return path == "d" || path == "e"; });
  Claims claims({{"a", 1}, {"b", 3}, {"c", 2}});
  REQUIRE(scan(dir.path(), ScanOptions{.threads = 1, .tracker = &claims}));
  CHECK(claims.order() == expected);
}

TEST_CASE("track: the largest claim left goes first, at any depth") {
  const test::TempDir dir;
  fs::create_directories(dir.path() / "x" / "x1");
  fs::create_directories(dir.path() / "x" / "x2");
  fs::create_directories(dir.path() / "y");
  Claims claims({{"x", 10}, {"y", 5}, {"x/x1", 2}, {"x/x2", 7}});
  REQUIRE(scan(dir.path(), ScanOptions{.threads = 1, .tracker = &claims}));
  CHECK(claims.order() == std::vector<std::string>{"x", "x/x2", "y", "x/x1"});
}

TEST_CASE("track: with claims on many workers every folder is read once and the counters are whole",
          "[threads]") {
  const test::TempDir dir;
  for (int a = 0; a < 6; ++a) {
    for (int b = 0; b < 6; ++b) {
      for (int c = 0; c < 6; ++c) {
        test::write_file(dir.path() / std::format("a{}/b{}/c{}/f", a, b, c), 1000 * (a + 1));
      }
    }
  }
  Claims claims({}, true);
  const auto result = scan(dir.path(), ScanOptions{.threads = 8, .tracker = &claims});
  REQUIRE(result);
  const std::vector<std::string> order = claims.order();
  CHECK(order.size() == 6 + 36 + 216);
  CHECK(std::set<std::string>(order.begin(), order.end()).size() == order.size());
  std::vector<TrackSample> samples(claims.tracks());
  REQUIRE(claims.sample(samples));
  std::uint64_t bytes = 0;
  for (std::uint32_t t = 0; t <= order.size(); ++t) {
    CHECK(samples[t].done());
    bytes += samples[t].bytes;
  }
  CHECK(bytes == result->root().total.allocated);
  CHECK(result->dirs.size() == 1 + order.size());
}

}  // namespace
}  // namespace maior
