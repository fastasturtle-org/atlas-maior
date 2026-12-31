#include "server/service.h"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "scan/os.h"
#include "support/sample_tree.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

// A scanner that holds each scan until the test lets it go.
class Gate {
 public:
  ScanFunction scanner() {
    return [this](const std::string& root, ScanProgress& progress,
                  std::stop_token) -> std::expected<ScanOutcome, std::string> {
      progress.files = 7;
      progress.dirs = 2;
      progress.allocated = 4096;
      std::unique_lock lock(mutex_);
      ++started_;
      changed_.notify_all();
      changed_.wait(lock, [this] { return released_ > 0; });
      --released_;
      if (fail_next_) {
        fail_next_ = false;
        return std::unexpected("cannot scan " + root);
      }
      return ScanOutcome{.tree = test::sample_tree(),
                         .errors = 1,
                         .read_errors = {{.path = "/r/private", .listing = true, .denied = true}}};
    };
  }

  void wait_started(int count) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return started_ >= count; });
  }

  void release(bool fail = false) {
    const std::lock_guard lock(mutex_);
    fail_next_ = fail;
    ++released_;
    changed_.notify_all();
  }

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  int started_ = 0;
  int released_ = 0;
  bool fail_next_ = false;
};

TEST_CASE("the first scan goes from scanning to ready") {
  Gate gate;
  Service service("/r", gate.scanner(), [](const std::string&) { return true; });
  CHECK(service.status().state == api::ScanState::scanning);
  CHECK((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(1);

  api::Status during = service.status();
  CHECK(during.state == api::ScanState::scanning);
  CHECK(during.root_path == "/r");
  CHECK(during.system == os::system_name());
  CHECK_FALSE(during.ready);
  REQUIRE(during.scanning);
  CHECK(during.scanning->files == 7);
  CHECK(during.scanning->dirs == 2);
  CHECK(during.scanning->allocated == 4096);
  CHECK_FALSE(during.scanning->expected);
  CHECK_FALSE((service.start_rescan() == api::RescanStart::started));

  gate.release();
  service.wait_until_idle();
  const api::Status after = service.status();
  CHECK(after.state == api::ScanState::ready);
  CHECK_FALSE(after.scanning);
  REQUIRE(after.ready);
  CHECK(after.ready->id == 1);
  REQUIRE(after.ready->read_errors.size() == 1);
  CHECK(after.ready->read_errors.front().path == "/r/private");
  CHECK(after.ready->stats.files == 4);
  CHECK(after.ready->stats.dirs == 3);
  CHECK(after.ready->stats.allocated == 1450);
  CHECK(after.ready->stats.errors == 1);
  CHECK(after.ready->stats.finished_unix_ms > 1'700'000'000'000);
}

TEST_CASE("the old tree stays in use during a rescan and after a failed one") {
  Gate gate;
  Service service("/r", gate.scanner(), [](const std::string&) { return true; });
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.release();
  service.wait_until_idle();
  const auto first = service.ready();
  REQUIRE(first);

  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(2);
  CHECK(service.ready() == first);
  const api::Status during = service.status();
  CHECK(during.state == api::ScanState::scanning);
  CHECK(during.ready == first);

  gate.release(true);
  service.wait_until_idle();
  const api::Status failed = service.status();
  CHECK(failed.state == api::ScanState::failed);
  CHECK(failed.error == "cannot scan /r");
  CHECK(failed.ready == first);

  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.release();
  service.wait_until_idle();
  const api::Status ready = service.status();
  CHECK(ready.state == api::ScanState::ready);
  CHECK_FALSE(ready.error);
  REQUIRE(ready.ready);
  CHECK(ready.ready->id == 3);
  // A request that took the first tree still has it.
  CHECK(first->tree->allocated(tree::kRoot) == 1450);
}

TEST_CASE("a failed first scan leaves no tree") {
  Gate gate;
  Service service("/r", gate.scanner(), [](const std::string&) { return true; });
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.release(true);
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::failed);
  CHECK_FALSE(service.ready());
}

TEST_CASE("the volume comes with a ready tree only") {
  Gate gate;
  std::vector<std::string> asked;
  Service service("/r", gate.scanner(), nullptr, [&](const std::string& path) {
    asked.push_back(path);
    return api::Volume{.total = 1000, .free = 250};
  });
  CHECK_FALSE(service.status().volume);
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(1);
  CHECK_FALSE(service.status().volume);
  gate.release();
  service.wait_until_idle();
  const api::Status ready = service.status();
  REQUIRE(ready.volume);
  CHECK(ready.volume->total == 1000);
  CHECK(ready.volume->free == 250);
  CHECK(asked == std::vector<std::string>{"/r"});
}

TEST_CASE("a scan expects the items of the saved scan of its root and saves its own") {
  const test::TempDir t;
  const std::filesystem::path file = t.path() / "scans.json";
  REQUIRE(save_scan(file, SavedScan{.root = "/other", .files = 1}));
  REQUIRE(save_scan(file, SavedScan{.root = "/r", .files = 100, .dirs = 10}));
  Gate gate;
  Service service("/r", gate.scanner(), nullptr, nullptr, std::nullopt,
                  EstimateSources{.saved_scans = file});
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(1);
  const api::Status during = service.status();
  REQUIRE(during.scanning);
  CHECK(during.scanning->expected ==
        api::ExpectedItems{.items = 110, .source = api::ExpectedSource::last_scan});
  gate.release();
  service.wait_until_idle();

  const auto scans = load_saved_scans(file);
  REQUIRE(scans.size() == 2);
  CHECK(scans[0].root == "/r");
  CHECK(scans[0].files == 4);
  CHECK(scans[0].dirs == 3);
  CHECK(scans[0].allocated == 1450);
  CHECK(scans[0].finished_unix_ms == service.status().ready->stats.finished_unix_ms);
  CHECK(scans[1].root == "/other");
}

TEST_CASE("a busy estimates file cannot hold a completed scan or block a rescan", "[threads]") {
  using namespace std::chrono_literals;
  const test::TempDir temp;
  const auto file = temp.path() / "scans.json";
  const SavedScan other{.root = "/other", .files = 123};
  REQUIRE(save_scan(file, other));
  const std::vector<std::string> argv{SET_WRITER, temp.path().string(), "hold-estimates"};
  auto child = os::spawn(argv, os::Output::capture, os::Output::discard, os::Input::pipe);
  REQUIRE(child);
  char ready{};
  REQUIRE(os::read_some(child->output, std::span(&ready, 1)) == 1);
  REQUIRE(ready == '!');

  Gate gate;
  Service service("/r", gate.scanner(), nullptr, nullptr, std::nullopt,
                  EstimateSources{.saved_scans = file});
  REQUIRE(service.start_rescan() == api::RescanStart::started);
  gate.release();
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (!service.ready() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(1ms);
  const bool published = service.ready() != nullptr;
  const bool stopping = service.cancel_scan();
  auto idle = std::async(std::launch::async, [&] { service.wait_until_idle(); });
  const auto status = idle.wait_for(2s);
  // Always release the other writer, including when the wait above timed out.
  REQUIRE(os::write_all(child->input, "g"));
  CHECK(os::wait_child(child->pid).value().code == 0);
  idle.get();
  CHECK(published);
  CHECK_FALSE(stopping);
  CHECK(status == std::future_status::ready);
  CHECK(service.status().state == api::ScanState::ready);
  CHECK(load_saved_scans(file) == std::vector{other});

  REQUIRE(service.start_rescan() == api::RescanStart::started);
  gate.release();
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::ready);
  const auto scans = load_saved_scans(file);
  REQUIRE(scans.size() == 2);
  CHECK(scans.front().root == "/r");
  CHECK(scans.back() == other);
}

TEST_CASE("the first scan of a volume root expects its used nodes, a rescan the tree it has") {
  Gate gate;
  const NodeProbe probe = [](const std::string& path) {
    return std::optional(os::VolumeNodes{.mount_point = path, .used = 50});
  };
  Service service("/r", gate.scanner(), nullptr, nullptr, std::nullopt,
                  EstimateSources{.nodes = probe});
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(1);
  CHECK(service.status().scanning->expected ==
        api::ExpectedItems{.items = 50, .source = api::ExpectedSource::volume});
  gate.release();
  service.wait_until_idle();

  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(2);
  CHECK(service.status().scanning->expected ==
        api::ExpectedItems{.items = 7, .source = api::ExpectedSource::last_scan});
  gate.release();
  service.wait_until_idle();
}

TEST_CASE("a scan that throws fails with the message and the next scan works") {
  int calls = 0;
  Service service(
      "/r",
      [&](const std::string&, ScanProgress&,
          std::stop_token) -> std::expected<ScanOutcome, std::string> {
        if (++calls == 1) throw std::length_error("tree is too large");
        return ScanOutcome{.tree = test::sample_tree()};
      },
      nullptr);
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  service.wait_until_idle();
  const api::Status failed = service.status();
  CHECK(failed.state == api::ScanState::failed);
  CHECK(failed.error == "the scan of /r failed: tree is too large");

  REQUIRE((service.start_rescan() == api::RescanStart::started));
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::ready);
}

TEST_CASE("a scan that throws something else fails too, and the next scan works") {
  int calls = 0;
  Service service(
      "/r",
      [&](const std::string&, ScanProgress&,
          std::stop_token) -> std::expected<ScanOutcome, std::string> {
        if (++calls == 1) throw 42;
        return ScanOutcome{.tree = test::sample_tree()};
      },
      nullptr);
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  service.wait_until_idle();
  const api::Status failed = service.status();
  CHECK(failed.state == api::ScanState::failed);
  CHECK(failed.error == "the scan of /r failed: an unknown error");
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::ready);
}

TEST_CASE("the end of the service stops a running scan, and the stopped scan is not saved") {
  const test::TempDir t;
  const std::filesystem::path file = t.path() / "scans.json";
  std::mutex mutex;
  std::condition_variable_any changed;
  bool started = false;
  const auto begin = std::chrono::steady_clock::now();
  {
    Service service(
        "/r",
        [&](const std::string&, ScanProgress&,
            std::stop_token stop) -> std::expected<ScanOutcome, std::string> {
          std::unique_lock lock(mutex);
          started = true;
          changed.notify_all();
          changed.wait_for(lock, stop, std::chrono::seconds(60), [] { return false; });
          if (stop.stop_requested()) return std::unexpected("stopped");
          return ScanOutcome{.tree = test::sample_tree()};
        },
        nullptr, nullptr, std::nullopt, EstimateSources{.saved_scans = file});
    REQUIRE((service.start_rescan() == api::RescanStart::started));
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return started; });
  }
  CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(10));
  CHECK_FALSE(std::filesystem::exists(file));
}

// A scanner that runs until it is stopped; with `finish` set it ends whole.
class StopGate {
 public:
  ScanFunction scanner() {
    return [this](const std::string&, ScanProgress&,
                  std::stop_token stop) -> std::expected<ScanOutcome, std::string> {
      std::unique_lock lock(mutex_);
      ++started_;
      changed_.notify_all();
      changed_.wait(lock, stop, [this] { return finish_; });
      if (finish_) {
        finish_ = false;
        return ScanOutcome{.tree = test::sample_tree()};
      }
      return std::unexpected("stopped");
    };
  }

  void wait_started(int count) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return started_ >= count; });
  }

  void finish() {
    const std::lock_guard lock(mutex_);
    finish_ = true;
    changed_.notify_all();
  }

 private:
  std::mutex mutex_;
  std::condition_variable_any changed_;
  int started_ = 0;
  bool finish_ = false;
};

TEST_CASE("a stopped first scan leaves no tree, is not saved, and a new scan works") {
  const test::TempDir t;
  const std::filesystem::path file = t.path() / "scans.json";
  StopGate gate;
  Service service("/r", gate.scanner(), nullptr, nullptr, std::nullopt,
                  EstimateSources{.saved_scans = file});
  CHECK_FALSE(service.cancel_scan());
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(1);
  CHECK(service.cancel_scan());
  service.wait_until_idle();
  const api::Status stopped = service.status();
  CHECK(stopped.state == api::ScanState::cancelled);
  CHECK(stopped.cancelled);
  CHECK_FALSE(stopped.error);
  CHECK_FALSE(stopped.ready);
  CHECK_FALSE(service.cancel_scan());
  CHECK_FALSE(std::filesystem::exists(file));

  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(2);
  CHECK(service.status().state == api::ScanState::scanning);
  CHECK_FALSE(service.status().cancelled);
  gate.finish();
  service.wait_until_idle();
  const api::Status ready = service.status();
  CHECK(ready.state == api::ScanState::ready);
  CHECK_FALSE(ready.cancelled);
  CHECK(std::filesystem::exists(file));
}

TEST_CASE("a stopped rescan keeps the tree before, also after a failed rescan") {
  Gate gate;
  Service service("/r", gate.scanner(), nullptr);
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.release();
  service.wait_until_idle();
  const auto first = service.ready();
  REQUIRE(first);
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.release(true);
  service.wait_until_idle();
  REQUIRE(service.status().state == api::ScanState::failed);

  // The gate scanner ignores the stop: a scan that ends whole after the stop still counts.
  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(3);
  CHECK(service.cancel_scan());
  gate.release();
  service.wait_until_idle();
  CHECK(service.status().state == api::ScanState::ready);
  CHECK_FALSE(service.status().cancelled);
  const auto second = service.ready();
  CHECK(second != first);

  REQUIRE((service.start_rescan() == api::RescanStart::started));
  gate.wait_started(4);
  CHECK(service.cancel_scan());
  gate.release(true);
  service.wait_until_idle();
  const api::Status kept = service.status();
  CHECK(kept.state == api::ScanState::ready);
  CHECK(kept.cancelled);
  CHECK_FALSE(kept.error);
  CHECK(kept.ready == second);
}

TEST_CASE("reveal goes to the reveal function") {
  std::vector<std::string> shown;
  Service service("/r", nullptr, [&](const std::string& path) {
    shown.push_back(path);
    return path != "/bad";
  });
  CHECK(service.reveal("/r/a"));
  CHECK_FALSE(service.reveal("/bad"));
  CHECK(shown == std::vector<std::string>{"/r/a", "/bad"});
}

}  // namespace
}  // namespace maior::server
