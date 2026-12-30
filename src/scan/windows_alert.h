#pragma once

// clang-format off
#include "scan/windows_util.h"
#include <commctrl.h>
// clang-format on

#include <array>
#include <chrono>
#include <stop_token>
#include <string>

#include "scan/os.h"

namespace maior::os::win {

// Own every string referenced by TASKDIALOGCONFIG until TaskDialogIndirect returns.
class AlertDialog {
 public:
  AlertDialog(const Alert& alert, std::stop_token stop);
  AlertDialog(const AlertDialog&) = delete;
  AlertDialog& operator=(const AlertDialog&) = delete;

  [[nodiscard]] bool expired() const;
  [[nodiscard]] TASKDIALOGCONFIG config() const;
  static HWND owner(std::string_view value);
  [[nodiscard]] AlertAnswer answer(HRESULT result, int button) const;

 private:
  std::stop_token stop_;
  std::chrono::steady_clock::time_point deadline_;
  std::wstring title_;
  std::wstring message_;
  std::wstring cancel_;
  std::wstring confirm_;
  std::array<TASKDIALOG_BUTTON, 2> buttons_;
};

}  // namespace maior::os::win
