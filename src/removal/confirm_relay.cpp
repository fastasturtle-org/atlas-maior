#include "removal/confirm_relay.h"

#include <format>
#include <utility>
#include <variant>

#include "removal/channel.h"
#include "removal/question_json.h"

namespace maior::removal {

ConfirmRelay::ConfirmRelay(std::string host, std::shared_ptr<Confirmation> confirmation,
                           std::function<void(std::string_view)> send, Launch launch)
    : host_(std::move(host)),
      confirmation_(std::move(confirmation)),
      send_(std::move(send)),
      launch_(std::move(launch)) {}

bool ConfirmRelay::handle_line(std::string_view line) {
  if (line.ends_with('\r')) line.remove_suffix(1);
  if (!line.starts_with("maior-confirm")) return false;
  if (!confirmation_) return true;
  constexpr std::string_view kEnd = "maior-confirm-end ";
  constexpr std::string_view kQuestion = "maior-confirm ";
  if (line.starts_with(kEnd)) {
    const std::string_view id = line.substr(kEnd.size());
    const std::lock_guard lock(mutex_);
    if (!open_id_.empty() && id == open_id_) dialog_.request_stop();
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
  start(id, rest.substr(id.size() + 1));
  return true;
}

void ConfirmRelay::start(std::string_view id, std::string_view json) {
  try {
    auto question = parse_question(json);
    if (!question) return reply(id, Answer::keep);
    std::visit([this](auto& q) { q.host = host_; }, *question);
    if (dialog_.joinable()) dialog_.join();

    std::string pending(id);
    auto ask = [this, question = std::move(*question)](std::stop_token stop) {
      Answer answer;
      try {
        answer = std::visit([&](const auto& q) { return confirmation_->ask(q, stop); }, question);
      } catch (...) {
        answer = Answer::keep;
      }
      std::string answered;
      {
        const std::lock_guard lock(mutex_);
        answered.swap(open_id_);
      }
      reply(answered, stop.stop_requested() ? Answer::keep : answer);
    };

    // Even an immediate answer waits for the successful launch to publish the id.
    const std::lock_guard lock(mutex_);
    dialog_ = launch_(std::move(ask));
    if (dialog_.joinable()) {
      open_id_.swap(pending);
      return;
    }
  } catch (...) {
    // No thread took responsibility for answering this question.
  }
  reply(id, Answer::keep);
}

void ConfirmRelay::reply(std::string_view id, Answer answer) noexcept {
  try {
    send_(std::format("confirm {} {}", id, answer == Answer::remove ? "remove" : "keep"));
  } catch (...) {
    // The channel may already have accepted the line. Never send a second answer.
  }
}

}  // namespace maior::removal
