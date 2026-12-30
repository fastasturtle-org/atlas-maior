#include "removal/confirm_relay.h"

#include <format>
#include <utility>
#include <variant>

#include "removal/channel.h"
#include "removal/question_json.h"

namespace maior::removal {

ConfirmRelay::ConfirmRelay(std::string host, std::shared_ptr<Confirmation> confirmation,
                           std::function<void(std::string_view)> send)
    : host_(std::move(host)), confirmation_(std::move(confirmation)), send_(std::move(send)) {}

ConfirmRelay::~ConfirmRelay() {
  {
    const std::lock_guard lock(mutex_);
    stop_.request_stop();
  }
  if (dialog_.joinable()) dialog_.join();
}

bool ConfirmRelay::handle_line(std::string_view line) {
  if (line.ends_with('\r')) line.remove_suffix(1);
  if (!line.starts_with("maior-confirm")) return false;
  if (!confirmation_) return true;
  constexpr std::string_view kEnd = "maior-confirm-end ";
  constexpr std::string_view kQuestion = "maior-confirm ";
  if (line.starts_with(kEnd)) {
    const std::string_view id = line.substr(kEnd.size());
    const std::lock_guard lock(mutex_);
    if (!open_id_.empty() && id == open_id_) stop_.request_stop();
    return true;
  }
  if (!line.starts_with(kQuestion)) return true;
  const std::string_view rest = line.substr(kQuestion.size());
  const std::string_view id = rest.substr(0, rest.find(' '));
  if (!channel_id(id) || id.size() == rest.size()) return true;
  bool busy = false;
  {
    const std::lock_guard lock(mutex_);
    busy = !open_id_.empty();
  }
  if (busy || line.size() > kChannelLineLimit) {
    reply(id, Answer::keep);
    return true;
  }
  start(std::string(id), std::string(rest.substr(id.size() + 1)));
  return true;
}

void ConfirmRelay::start(std::string id, const std::string& json) {
  auto question = parse_question(json);
  if (!question) {
    reply(id, Answer::keep);
    return;
  }
  std::visit([this](auto& q) { q.host = host_; }, *question);
  // The thread of the last dialog has given its answer and is about to end.
  if (dialog_.joinable()) dialog_.join();
  std::stop_token stop;
  {
    const std::lock_guard lock(mutex_);
    stop_ = std::stop_source();
    stop = stop_.get_token();
    open_id_ = id;
  }
  dialog_ = std::thread([this, id = std::move(id), question = std::move(*question), stop] {
    const Answer answer =
        std::visit([&](const auto& q) { return confirmation_->ask(q, stop); }, question);
    {
      const std::lock_guard lock(mutex_);
      open_id_.clear();
    }
    reply(id, answer);
  });
}

void ConfirmRelay::reply(std::string_view id, Answer answer) {
  send_(std::format("confirm {} {}", id, answer == Answer::remove ? "remove" : "keep"));
}

}  // namespace maior::removal
