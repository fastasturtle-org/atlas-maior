#include "removal/channel.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <string>
#include <vector>

namespace maior::removal {
namespace {

using namespace std::chrono_literals;
using Catch::Matchers::StartsWith;

// The standard output of the server: the lines that the channel wrote.
class Output {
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

struct Channel {
  explicit Channel(std::chrono::milliseconds limit = 30s)
      : confirmation([this](std::string_view line) { output.write(line); }, limit) {}

  std::future<Answer> ask(std::stop_token stop = {}) {
    return std::async(std::launch::async, [this, stop] {
      return confirmation.ask(
          Question{.host = "x", .path = "/t/cache", .dir = true, .allocated = 4096, .files = 3},
          stop);
    });
  }
  // The id of the question line `index`.
  std::string id(std::size_t index = 0) {
    const std::string line = output.wait_line(index);
    REQUIRE_THAT(line, StartsWith("maior-confirm "));
    return line.substr(14, 16);
  }

  Output output;
  ChannelConfirmation confirmation;
};

TEST_CASE("a question goes out as one line with a new id and the fields") {
  Channel channel;
  auto answer = channel.ask();
  const std::string line = channel.output.wait_line(0);
  const std::string id = line.substr(14, 16);
  CHECK(channel_id(id));
  CHECK(line == "maior-confirm " + id +
                    R"( {"kind":"item","path":"/t/cache","dir":true,"allocated":4096,"files":3})");
  channel.confirmation.input("confirm " + id + " keep\n");
  CHECK(answer.get() == Answer::keep);
  auto second = channel.ask();
  CHECK(channel.id(2) != id);
  channel.confirmation.input("confirm " + channel.id(2) + " keep\n");
  CHECK(second.get() == Answer::keep);
}

TEST_CASE("only remove with the id of the question removes") {
  Channel channel;
  auto answer = channel.ask();
  const std::string id = channel.id();
  channel.confirmation.input("confirm " + id + " remove\n");
  CHECK(answer.get() == Answer::remove);
  CHECK(channel.output.lines().size() == 1);
}

TEST_CASE("keep from the peer gives keep and the end line") {
  Channel channel;
  auto answer = channel.ask();
  const std::string id = channel.id();
  channel.confirmation.input("confirm " + id + " keep\r\n");
  CHECK(answer.get() == Answer::keep);
  CHECK(channel.output.wait_line(1) == "maior-confirm-end " + id);
}

TEST_CASE("an answer may come in pieces") {
  Channel channel;
  auto answer = channel.ask();
  const std::string id = channel.id();
  channel.confirmation.input("conf");
  channel.confirmation.input("irm " + id.substr(0, 5));
  channel.confirmation.input(id.substr(5) + " rem");
  channel.confirmation.input("ove\nnext");
  CHECK(answer.get() == Answer::remove);
}

TEST_CASE("another id, another word or another line counts as nothing") {
  Channel channel(300ms);
  auto answer = channel.ask();
  const std::string id = channel.id();
  channel.confirmation.input("confirm 0000000000000000 remove\n");
  channel.confirmation.input("confirm " + id + " yes\n");
  channel.confirmation.input("confirm " + id + " remove now\n");
  channel.confirmation.input("confirm  " + id + " remove\n");
  channel.confirmation.input(" confirm " + id + " remove\n");
  channel.confirmation.input("confirm " + id + "\n");
  channel.confirmation.input("hello\n");
  // A line too long to be an answer, even when it ends like one.
  channel.confirmation.input(std::string(1000, 'x') + "confirm " + id + " remove\n");
  CHECK(answer.get() == Answer::keep);
  CHECK(channel.output.wait_line(1) == "maior-confirm-end " + id);
}

TEST_CASE("an answer before the question is not the answer of the question") {
  Channel channel(300ms);
  channel.confirmation.input("confirm 0123456789abcdef remove\n");
  auto answer = channel.ask();
  const std::string id = channel.id();
  CHECK(answer.get() == Answer::keep);
  // A late answer of that question is no answer of the next one either.
  channel.confirmation.input("confirm " + id + " remove\n");
  auto next = channel.ask();
  (void)channel.id(2);
  CHECK(next.get() == Answer::keep);
}

TEST_CASE("the time limit gives keep and the end line") {
  Channel channel(50ms);
  auto answer = channel.ask();
  const std::string id = channel.id();
  CHECK(answer.get() == Answer::keep);
  CHECK(channel.output.wait_line(1) == "maior-confirm-end " + id);
}

TEST_CASE("a stop request gives keep and the end line") {
  Channel channel;
  std::stop_source stop;
  auto answer = channel.ask(stop.get_token());
  const std::string id = channel.id();
  stop.request_stop();
  CHECK(answer.get() == Answer::keep);
  CHECK(channel.output.wait_line(1) == "maior-confirm-end " + id);
}

TEST_CASE("the end of the input gives keep, and later questions get keep at once") {
  Channel channel;
  auto answer = channel.ask();
  const std::string id = channel.id();
  channel.confirmation.input({});
  CHECK(answer.get() == Answer::keep);
  CHECK(channel.output.wait_line(1) == "maior-confirm-end " + id);
  CHECK(channel.ask().get() == Answer::keep);
  CHECK(channel.output.lines().size() == 2);
}

TEST_CASE("a set question goes out with its kind") {
  Channel channel;
  auto answer = std::async(std::launch::async, [&] {
    return channel.confirmation.ask(
        SetQuestion{.places = 2, .allocated = 10, .files = 2, .largest = {{"/a", 5}, {"/b", 5}}},
        {});
  });
  const std::string line = channel.output.wait_line(0);
  CHECK_THAT(line, Catch::Matchers::ContainsSubstring(R"( {"kind":"set","places":2,)"));
  channel.confirmation.input("confirm " + line.substr(14, 16) + " remove\n");
  CHECK(answer.get() == Answer::remove);
}

TEST_CASE("an id has 16 hex digits") {
  CHECK(channel_id("0123456789abcdef"));
  CHECK_FALSE(channel_id("0123456789ABCDEF"));
  CHECK_FALSE(channel_id("0123456789abcde"));
  CHECK_FALSE(channel_id("0123456789abcdef0"));
  CHECK_FALSE(channel_id("0123456789abcdeg"));
  CHECK_FALSE(channel_id(""));
}

}  // namespace
}  // namespace maior::removal
