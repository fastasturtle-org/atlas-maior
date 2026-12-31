#include "removal/confirm_relay.h"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "support/delete_fakes.h"

namespace maior::removal {
namespace {

using namespace std::chrono_literals;

constexpr std::string_view kId = "0123456789abcdef";
constexpr std::string_view kOther = "fedcba9876543210";
constexpr std::string_view kItem =
    R"({"kind":"item","path":"/home/u/cache","dir":true,"allocated":4100000000,"files":80371})";
constexpr std::string_view kSet =
    R"({"kind":"set","places":5,"allocated":10,"files":7,"largest":[{"path":"/a",)"
    R"("allocated":4}],"folders":[{"path":"~","places":5,"below":true}],"kept":1})";

std::string question(std::string_view id, std::string_view json = kItem) {
  return std::format("maior-confirm {} {}", id, json);
}

// The input of ssh: the lines that the relay sent.
class Sent {
 public:
  void write(std::string_view line) {
    const std::lock_guard lock(mutex_);
    lines_.emplace_back(line);
    changed_.notify_all();
  }
  std::string wait_line(std::size_t index) {
    std::unique_lock lock(mutex_);
    REQUIRE(changed_.wait_for(lock, 30s, [&] { return lines_.size() > index; }));
    return lines_[index];
  }
  std::vector<std::string> lines() {
    const std::lock_guard lock(mutex_);
    return lines_;
  }

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<std::string> lines_;
};

struct Relay {
  explicit Relay(Answer answer, bool with_confirmation = true)
      : fake(std::make_shared<test::FakeConfirmation>(answer)) {
    relay.emplace("build-host", with_confirmation ? fake : nullptr,
                  [this](std::string_view line) { sent.write(line); });
  }

  std::shared_ptr<test::FakeConfirmation> fake;
  Sent sent;
  std::optional<ConfirmRelay> relay;
};

TEST_CASE("a valid question is asked with the host name, and the answer goes back") {
  Relay r(Answer::remove);
  CHECK(r.relay->handle_line(question(kId)));
  CHECK(r.sent.wait_line(0) == "confirm 0123456789abcdef remove");
  const auto asked = r.fake->asked();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].host == "build-host");
  CHECK(asked[0].path == "/home/u/cache");
  CHECK(asked[0].dir);
  CHECK(asked[0].allocated == 4'100'000'000);
  CHECK(asked[0].files == 80'371);
}

TEST_CASE("Cancel in the dialog gives keep") {
  Relay r(Answer::keep);
  CHECK(r.relay->handle_line(question(kId) + "\r"));
  CHECK(r.sent.wait_line(0) == "confirm 0123456789abcdef keep");
}

TEST_CASE("a set question is asked with the host name") {
  Relay r(Answer::remove);
  CHECK(r.relay->handle_line(question(kId, kSet)));
  CHECK(r.sent.wait_line(0) == "confirm 0123456789abcdef remove");
  const auto asked = r.fake->asked_sets();
  REQUIRE(asked.size() == 1);
  CHECK(asked[0].host == "build-host");
  CHECK(asked[0].places == 5);
  CHECK(asked[0].largest.size() == 1);
  CHECK(asked[0].folders.size() == 1);
  CHECK(asked[0].kept == 1);
}

TEST_CASE("a failed dialog launch answers keep once and leaves the next question free",
          "[startup]") {
  auto fake = std::make_shared<test::FakeConfirmation>(Answer::remove);
  Sent sent;
  bool empty = false;
  SECTION("the system cannot start a thread") {}
  SECTION("no worker started") { empty = true; }
  auto launch = [empty, first = true](ConfirmRelay::Work task) mutable {
    if (std::exchange(first, false)) {
      if (empty) return std::jthread{};
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    }
    return std::jthread(std::move(task));
  };
  {
    ConfirmRelay relay("build-host", fake, [&](std::string_view line) { sent.write(line); },
                       launch);
    CHECK(relay.handle_line(question(kId)));
    CHECK(sent.lines() == std::vector<std::string>{"confirm 0123456789abcdef keep"});
    CHECK(fake->asked().empty());
    CHECK(relay.handle_line(question(kOther)));
    CHECK(sent.wait_line(1) == "confirm fedcba9876543210 remove");
  }
  CHECK(fake->asked().size() == 1);
  CHECK(sent.lines().size() == 2);
}

TEST_CASE("a throwing dialog answers keep once and the next dialog can answer", "[startup]") {
  Relay r(Answer::remove);
  std::string_view json = kItem;
  SECTION("one item") {}
  SECTION("a review list") { json = kSet; }
  r.fake->before_answer([first = true]() mutable {
    if (std::exchange(first, false)) throw std::runtime_error("dialog failed");
  });
  CHECK(r.relay->handle_line(question(kId, json)));
  CHECK(r.sent.wait_line(0) == "confirm 0123456789abcdef keep");
  CHECK(r.relay->handle_line(question(kOther, json)));
  CHECK(r.sent.wait_line(1) == "confirm fedcba9876543210 remove");
  r.relay.reset();
  CHECK(r.sent.lines().size() == 2);
  CHECK((json == kItem ? r.fake->asked().size() : r.fake->asked_sets().size()) == 2);
}

TEST_CASE("a failed send never produces a second answer", "[startup]") {
  Sent sent;
  auto fake = std::make_shared<test::FakeConfirmation>(Answer::keep);
  {
    ConfirmRelay relay("build-host", fake, [&](std::string_view line) {
      sent.write(line);
      throw std::runtime_error("channel closed after write");
    });
    CHECK(relay.handle_line(question(kId)));
    CHECK(sent.wait_line(0) == "confirm 0123456789abcdef keep");
  }
  CHECK(sent.lines().size() == 1);
}

TEST_CASE("a bad line gets keep without a question to the dialog") {
  Relay r(Answer::remove);
  CHECK(r.relay->handle_line(question(kId, R"({"kind":"item","path":7})")));
  CHECK(r.sent.wait_line(0) == "confirm 0123456789abcdef keep");
  CHECK(r.relay->handle_line(question(kOther, "{not json")));
  CHECK(r.sent.wait_line(1) == "confirm fedcba9876543210 keep");
  const std::string huge = std::format(R"({{"kind":"item","path":"/{}","dir":false,)"
                                       R"("allocated":1,"files":1}})",
                                       std::string(kChannelLineLimit, 'x'));
  CHECK(r.relay->handle_line(question(kId, huge)));
  CHECK(r.sent.wait_line(2) == "confirm 0123456789abcdef keep");
  CHECK(r.fake->asked().empty());
}

TEST_CASE("a question with a bad id gets no answer") {
  Relay r(Answer::remove);
  CHECK(r.relay->handle_line(question("0123", kItem)));
  CHECK(r.relay->handle_line(question("0123456789ABCDEF", kItem)));
  CHECK(r.relay->handle_line(std::string("maior-confirm ") + std::string(kId)));
  CHECK(r.relay->handle_line("maior-confirm"));
  std::this_thread::sleep_for(50ms);
  CHECK(r.sent.lines().empty());
  CHECK(r.fake->asked().empty());
}

TEST_CASE("a second question while a dialog is open gets keep at once") {
  Relay r(Answer::remove);
  r.fake->hold();
  CHECK(r.relay->handle_line(question(kId)));
  r.fake->wait_asked(1);
  CHECK(r.relay->handle_line(question(kOther)));
  CHECK(r.sent.wait_line(0) == "confirm fedcba9876543210 keep");
  r.fake->let_go();
  CHECK(r.sent.wait_line(1) == "confirm 0123456789abcdef remove");
  CHECK(r.fake->asked().size() == 1);
  // After the answer the next question is asked again.
  CHECK(r.relay->handle_line(question(kOther)));
  CHECK(r.sent.wait_line(2) == "confirm fedcba9876543210 remove");
}

TEST_CASE("the end line of the open question closes its dialog") {
  Relay r(Answer::remove);
  r.fake->hold();
  CHECK(r.relay->handle_line(question(kId)));
  r.fake->wait_asked(1);
  CHECK(r.relay->handle_line(std::format("maior-confirm-end {}", kOther)));
  CHECK(r.relay->handle_line(std::format("maior-confirm-end {}", kId)));
  CHECK(r.sent.wait_line(0) == "confirm 0123456789abcdef keep");
  CHECK(r.sent.lines().size() == 1);
}

TEST_CASE("the end of the relay closes its dialog") {
  Relay r(Answer::remove);
  r.fake->hold();
  CHECK(r.relay->handle_line(question(kId)));
  r.fake->wait_asked(1);
  r.relay.reset();
  CHECK(r.sent.lines() == std::vector<std::string>{"confirm 0123456789abcdef keep"});
}

TEST_CASE("without a confirmation the lines of the channel are taken and never answered") {
  Relay r(Answer::remove, false);
  CHECK(r.relay->handle_line(question(kId)));
  CHECK(r.relay->handle_line(question(kId, "{bad")));
  CHECK(r.relay->handle_line(std::format("maior-confirm-end {}", kId)));
  CHECK_FALSE(r.relay->handle_line("maior: serving /home/u"));
  CHECK_FALSE(r.relay->handle_line(""));
  std::this_thread::sleep_for(50ms);
  CHECK(r.sent.lines().empty());
  CHECK(r.fake->asked().empty());
}

TEST_CASE("other lines are not of the channel") {
  Relay r(Answer::remove);
  CHECK_FALSE(r.relay->handle_line("hello"));
  CHECK_FALSE(r.relay->handle_line(" maior-confirm 0123456789abcdef {}"));
}

}  // namespace
}  // namespace maior::removal
