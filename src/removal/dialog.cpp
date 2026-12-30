#include "removal/dialog.h"

#include <array>
#include <format>
#include <vector>

#include "scan/os.h"
#include "util/utf8.h"

namespace maior::removal {
namespace {

std::size_t decode(std::string_view text, std::size_t i, char32_t& code) {
  return decode_utf8(text, i, code);
}

bool hidden_or_control(char32_t code) { return control_char(code) || deceptive_char(code); }

std::string host_line(const std::string& host) {
  return host.empty() ? std::string() : std::format("On {}:\n", shown_path(host));
}

}  // namespace

std::string shown_path(std::string_view path) {
  const std::string text = to_utf8_lossy(path);
  std::string shown;
  shown.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    char32_t code = 0;
    const std::size_t length = decode(text, i, code);
    if (hidden_or_control(code)) {
      shown += '?';
    } else {
      shown.append(text, i, length);
    }
    i += length;
  }
  return shown;
}

std::string shown_path(std::string_view path, std::size_t limit) {
  const std::string shown = shown_path(path);
  std::vector<std::size_t> starts;
  for (std::size_t i = 0; i < shown.size();) {
    starts.push_back(i);
    char32_t code = 0;
    i += decode(shown, i, code);
  }
  if (starts.size() <= limit || limit < 2) return shown;
  const std::size_t head = (limit - 1) / 2;
  const std::size_t tail = limit - 1 - head;
  return shown.substr(0, starts[head]) + "…" + shown.substr(starts[starts.size() - tail]);
}

std::string shown_size(std::uint64_t bytes) {
  constexpr std::array<const char*, 6> kUnits{"KB", "MB", "GB", "TB", "PB", "EB"};
  if (bytes < 1000) return std::format("{} bytes", bytes);
  double value = static_cast<double>(bytes) / 1000;
  std::size_t unit = 0;
  while (value >= 999.95 && unit + 1 < kUnits.size()) {
    value /= 1000;
    ++unit;
  }
  return std::format("{:.1f} {}", value, kUnits[unit]);
}

std::string grouped(std::uint64_t n) {
  std::string digits = std::to_string(n);
  for (std::size_t at = digits.size(); at > 3; at -= 3) digits.insert(at - 3, ",");
  return digits;
}

DialogText dialog_text(const Question& question) {
  std::string what;
  if (question.dir) {
    what = std::format("{} on disk, {} {}.", shown_size(question.allocated),
                       grouped(question.files), question.files == 1 ? "file" : "files");
  } else {
    what = std::format("{} on disk.", shown_size(question.allocated));
  }
  return DialogText{
      .title = "Delete forever?",
      .message = std::format("{}{}\n\n{}\n\nThe files are erased now and cannot be restored.",
                             host_line(question.host), shown_path(question.path), what),
  };
}

DialogText dialog_text(const SetQuestion& question) {
  const auto count = [](std::uint64_t n, std::string_view one, std::string_view many) {
    return std::format("{} {}", grouped(n), n == 1 ? one : many);
  };
  std::string message =
      std::format("{}{} on disk, {}.\n", host_line(question.host), shown_size(question.allocated),
                  count(question.files, "file", "files"));
  for (const SetPlace& place : question.largest) {
    message += std::format("\n{} ({})", shown_path(place.path, kSetDialogPathLength),
                           shown_size(place.allocated));
  }
  if (question.places > question.largest.size()) {
    message += std::format("\nand {} more", grouped(question.places - question.largest.size()));
  }
  message += '\n';
  if (!question.folders.empty()) {
    message += "\nIn these folders:";
    for (const SetFolder& folder : question.folders) {
      std::string shown = shown_path(folder.path, kSetDialogPathLength);
      if (folder.below) shown += shown.ends_with('/') ? "…" : "/…";
      message += std::format("\n{} — {}", shown, count(folder.places, "item", "items"));
    }
    message += '\n';
  }
  message += "\nThe files are erased now and cannot be restored.";
  return DialogText{
      .title = std::format("Delete {} forever?", count(question.places, "item", "items")),
      .message = std::move(message),
  };
}

namespace {

class SystemDialog final : public Confirmation {
 public:
  Answer ask(const Question& question, std::stop_token stop) override {
    return show(dialog_text(question), std::move(stop));
  }
  Answer ask(const SetQuestion& question, std::stop_token stop) override {
    return show(dialog_text(question), std::move(stop));
  }

 private:
  static Answer show(DialogText text, std::stop_token stop) {
    const os::Alert alert{.title = std::move(text.title),
                          .message = std::move(text.message),
                          .cancel_button = "Cancel",
                          .confirm_button = "Delete forever"};
    return os::show_alert(alert, std::move(stop)) == os::AlertAnswer::confirm ? Answer::remove
                                                                              : Answer::keep;
  }
};

}  // namespace

std::shared_ptr<Confirmation> system_dialog() { return std::make_shared<SystemDialog>(); }

}  // namespace maior::removal
