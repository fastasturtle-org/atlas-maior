#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

#include "removal/confirmation.h"

namespace maior::removal {

// A question line of a host is refused above this size.
inline constexpr std::size_t kChannelLineLimit = 64 * 1024;

// The local end of the confirmation channel of one host (`maior serve --confirm-remote` there).
// A `maior-confirm <id> <JSON>` line is checked, gets the host name that the human gave, and
// goes to the confirmation on a thread of its own; the answer goes back as `confirm <id>
// remove|keep`. A line that fails the check, or a question while another one is open, gets keep
// at once. Without a confirmation (delete is off here) the lines are taken and never answered.
class ConfirmRelay {
 public:
  // send writes one line (without '\n') to the input of the host; it is called from the thread
  // of the dialog and must stay valid until the relay is destroyed.
  ConfirmRelay(std::string host, std::shared_ptr<Confirmation> confirmation,
               std::function<void(std::string_view)> send);
  ConfirmRelay(const ConfirmRelay&) = delete;
  ConfirmRelay& operator=(const ConfirmRelay&) = delete;
  // Closes an open dialog (a stop request) and waits for its thread.
  ~ConfirmRelay();

  // True for a line of the channel (maior-confirm, maior-confirm-end): it is never shown. Lines
  // come from one thread.
  bool handle_line(std::string_view line);

 private:
  void start(std::string id, const std::string& json);
  void reply(std::string_view id, Answer answer);

  std::string host_;
  std::shared_ptr<Confirmation> confirmation_;
  std::function<void(std::string_view)> send_;
  std::mutex mutex_;
  std::string open_id_;  // empty when no dialog is open
  std::stop_source stop_;
  std::thread dialog_;
};

}  // namespace maior::removal
