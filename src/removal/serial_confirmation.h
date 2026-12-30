#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>

#include "removal/confirmation.h"

namespace maior::removal {

// One dialog at a time for the local tree and every host: a second question waits until the
// first has its answer. A stop request ends the wait with keep.
class SerialConfirmation final : public Confirmation {
 public:
  explicit SerialConfirmation(std::shared_ptr<Confirmation> inner) : inner_(std::move(inner)) {}

  Answer ask(const Question& question, std::stop_token stop) override;
  Answer ask(const SetQuestion& question, std::stop_token stop) override;

 private:
  template <class Q>
  Answer serial(const Q& question, const std::stop_token& stop);

  std::shared_ptr<Confirmation> inner_;
  std::mutex mutex_;
  std::condition_variable_any changed_;
  bool busy_ = false;
};

}  // namespace maior::removal
