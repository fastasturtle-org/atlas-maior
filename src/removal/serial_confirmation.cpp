#include "removal/serial_confirmation.h"

namespace maior::removal {

template <class Q>
Answer SerialConfirmation::serial(const Q& question, const std::stop_token& stop) {
  {
    std::unique_lock lock(mutex_);
    if (!changed_.wait(lock, stop, [this] { return !busy_; })) return Answer::keep;
    busy_ = true;
  }
  const Answer answer = inner_->ask(question, stop);
  {
    const std::lock_guard lock(mutex_);
    busy_ = false;
  }
  changed_.notify_all();
  return answer;
}

Answer SerialConfirmation::ask(const Question& question, std::stop_token stop) {
  return serial(question, stop);
}

Answer SerialConfirmation::ask(const SetQuestion& question, std::stop_token stop) {
  return serial(question, stop);
}

}  // namespace maior::removal
