#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "removal/confirmation.h"

namespace maior::removal {

// The dialog on the other end has 120 s; the host waits a little longer.
inline constexpr std::chrono::milliseconds kChannelWait{130'000};

// 16 hex digits, as each question gets a new one.
[[nodiscard]] bool channel_id(std::string_view text);

// The confirmation of `maior serve --confirm-remote`: the question goes out as the line
// `maior-confirm <id> <JSON>`, and only the input line `confirm <id> remove` with the same id
// gives remove. `confirm <id> keep`, the time limit, a stop request and the end of the input give
// keep, and then the line `maior-confirm-end <id>` goes out.
class ChannelConfirmation final : public Confirmation {
 public:
  // write_line writes one whole line (without '\n') and flushes it.
  explicit ChannelConfirmation(std::function<void(std::string_view)> write_line,
                               std::chrono::milliseconds limit = kChannelWait);

  Answer ask(const Question& question, std::stop_token stop) override;
  Answer ask(const SetQuestion& question, std::stop_token stop) override;

  // A piece of the standard input, as read; an empty piece is the end of the input.
  void input(std::string_view piece);

 private:
  Answer wait_for_answer(const std::string& json, const std::stop_token& stop);
  void line(std::string_view text);

  std::function<void(std::string_view)> write_line_;
  std::chrono::milliseconds limit_;
  std::mutex asking_;  // one question at a time
  std::mutex mutex_;
  std::condition_variable_any changed_;
  std::string partial_;
  bool skipping_ = false;  // in a line that was too long
  bool ended_ = false;
  std::string open_id_;
  std::optional<Answer> answer_;
};

}  // namespace maior::removal
