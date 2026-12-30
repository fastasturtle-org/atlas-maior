#include "removal/channel.h"

#include <algorithm>
#include <format>
#include <random>

#include "removal/question_json.h"

namespace maior::removal {
namespace {

// An answer line is about 40 bytes; a longer line is no answer.
constexpr std::size_t kAnswerLineLimit = 256;

std::string random_id() {
  std::random_device random;
  const std::uint64_t high = random();
  const std::uint64_t low = random();
  return std::format("{:016x}", (high << 32) | (low & 0xffff'ffffU));
}

}  // namespace

bool channel_id(std::string_view text) {
  return text.size() == 16 && std::ranges::all_of(text, [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

ChannelConfirmation::ChannelConfirmation(std::function<void(std::string_view)> write_line,
                                         std::chrono::milliseconds limit)
    : write_line_(std::move(write_line)), limit_(limit) {}

Answer ChannelConfirmation::ask(const Question& question, std::stop_token stop) {
  return wait_for_answer(question_json(question), stop);
}

Answer ChannelConfirmation::ask(const SetQuestion& question, std::stop_token stop) {
  return wait_for_answer(question_json(question), stop);
}

Answer ChannelConfirmation::wait_for_answer(const std::string& json, const std::stop_token& stop) {
  const std::lock_guard asking(asking_);
  const std::string id = random_id();
  {
    const std::lock_guard lock(mutex_);
    if (ended_) return Answer::keep;
    open_id_ = id;
    answer_.reset();
  }
  write_line_(std::format("maior-confirm {} {}", id, json));
  Answer answer = Answer::keep;
  {
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, stop, limit_, [this] { return answer_.has_value() || ended_; });
    if (answer_ && !stop.stop_requested()) answer = *answer_;
    open_id_.clear();
    answer_.reset();
  }
  if (answer != Answer::remove) write_line_(std::format("maior-confirm-end {}", id));
  return answer;
}

void ChannelConfirmation::input(std::string_view piece) {
  const std::lock_guard lock(mutex_);
  if (piece.empty()) {
    ended_ = true;
    changed_.notify_all();
    return;
  }
  while (!piece.empty()) {
    const std::size_t end = piece.find('\n');
    const std::string_view part = piece.substr(0, end);
    if (!skipping_) partial_.append(part);
    if (partial_.size() > kAnswerLineLimit) {
      partial_.clear();
      skipping_ = true;
    }
    if (end == std::string_view::npos) break;
    if (!skipping_) line(partial_);
    partial_.clear();
    skipping_ = false;
    piece.remove_prefix(end + 1);
  }
}

// Called with mutex_ held.
void ChannelConfirmation::line(std::string_view text) {
  if (text.ends_with('\r')) text.remove_suffix(1);
  constexpr std::string_view kPrefix = "confirm ";
  if (!text.starts_with(kPrefix)) return;
  text.remove_prefix(kPrefix.size());
  const std::size_t space = text.find(' ');
  if (space == std::string_view::npos) return;
  const std::string_view id = text.substr(0, space);
  const std::string_view word = text.substr(space + 1);
  if (open_id_.empty() || id != open_id_ || answer_) return;
  if (word == "remove") {
    answer_ = Answer::remove;
  } else if (word == "keep") {
    answer_ = Answer::keep;
  } else {
    return;
  }
  changed_.notify_all();
}

}  // namespace maior::removal
