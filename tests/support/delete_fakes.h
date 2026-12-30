#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

#include "removal/confirmation.h"
#include "server/service.h"
#include "server/system.h"

namespace maior::test {

// Answers like the dialog would, without a dialog. hold() keeps the answer back until let_go();
// a stop request ends the wait with keep, as the dialog does.
class FakeConfirmation final : public removal::Confirmation {
 public:
  explicit FakeConfirmation(removal::Answer answer) : answer_(answer) {}

  removal::Answer ask(const removal::Question& question, std::stop_token stop) override {
    std::unique_lock lock(mutex_);
    asked_.push_back(question);
    return answer(lock, stop);
  }
  removal::Answer ask(const removal::SetQuestion& question, std::stop_token stop) override {
    std::unique_lock lock(mutex_);
    asked_sets_.push_back(question);
    return answer(lock, stop);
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
  void wait_asked(std::size_t count) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return asked_.size() + asked_sets_.size() >= count; });
  }
  void before_answer(std::function<void()> action) { before_answer_ = std::move(action); }
  [[nodiscard]] std::vector<removal::Question> asked() {
    const std::lock_guard lock(mutex_);
    return asked_;
  }
  [[nodiscard]] std::vector<removal::SetQuestion> asked_sets() {
    const std::lock_guard lock(mutex_);
    return asked_sets_;
  }

 private:
  removal::Answer answer(std::unique_lock<std::mutex>& lock, const std::stop_token& stop) {
    changed_.notify_all();
    changed_.wait(lock, stop, [this] { return !held_; });
    if (stop.stop_requested()) return removal::Answer::keep;
    if (before_answer_) before_answer_();
    return answer_;
  }

  removal::Answer answer_;
  std::mutex mutex_;
  std::condition_variable_any changed_;
  bool held_ = false;
  std::vector<removal::Question> asked_;
  std::vector<removal::SetQuestion> asked_sets_;
  std::function<void()> before_answer_;
};

// A real scan of a temp tree; hold() keeps the next scans waiting.
class HeldScans {
 public:
  server::ScanFunction scanner() {
    return [this](const std::string& root, ScanProgress& progress, std::stop_token stop) {
      {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return !held_; });
      }
      return server::disk_scanner(2)(root, progress, std::move(stop));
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

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  bool held_ = false;
};

}  // namespace maior::test
