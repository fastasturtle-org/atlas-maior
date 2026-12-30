#include "scan/windows_alert.h"

#include <tlhelp32.h>

#include <atomic>
#include <charconv>
#include <cstdlib>
#include <utility>

namespace maior::os {
namespace win {
namespace {

// A distinct id: no standard dialog result (including Enter or Escape) means delete.
constexpr int kDelete = 101;
std::atomic<bool> desktop = false;

DWORD parent_process() {
  const Fd processes = own(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
  if (processes.get() == -1) return 0;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (!::Process32FirstW(handle_of(processes), &entry)) return 0;
  do {
    if (entry.th32ProcessID == ::GetCurrentProcessId()) return entry.th32ParentProcessID;
  } while (::Process32NextW(handle_of(processes), &entry));
  return 0;
}

void raise_question(HWND window) {
  constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
  ::SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, flags | SWP_SHOWWINDOW);
  if (::SetForegroundWindow(window)) return;
  // A browser click does not always grant the server foreground permission.
  // Show the unowned question once, then release the topmost flag on activation.
  if (!::GetWindow(window, GW_OWNER)) {
    ::SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, flags);
  }
  FLASHWINFO flash{sizeof(FLASHWINFO), window, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0};
  ::FlashWindowEx(&flash);
}

HRESULT CALLBACK on_event(HWND window, UINT event, WPARAM, LPARAM, LONG_PTR data) {
  if (event == TDN_CREATED) raise_question(window);
  if (event == TDN_TIMER) {
    if (reinterpret_cast<const AlertDialog*>(data)->expired()) {
      ::PostMessageW(window, TDM_CLICK_BUTTON, IDCANCEL, 0);
    } else if (::GetForegroundWindow() == window && !::GetWindow(window, GW_OWNER) &&
               (::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
      ::SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
  }
  return S_OK;
}

}  // namespace

AlertDialog::AlertDialog(const Alert& alert, std::stop_token stop)
    : stop_(std::move(stop)),
      deadline_(std::chrono::steady_clock::now() + alert.timeout),
      title_(to_wide(alert.title)),
      message_(to_wide(alert.message)),
      cancel_(to_wide(alert.cancel_button)),
      confirm_(to_wide(alert.confirm_button)),
      buttons_{{{IDCANCEL, cancel_.c_str()}, {kDelete, confirm_.c_str()}}} {}

bool AlertDialog::expired() const {
  return stop_.stop_requested() || std::chrono::steady_clock::now() >= deadline_;
}

HWND AlertDialog::owner(std::string_view value) {
  std::uintptr_t handle = 0;
  if (value.empty()) return nullptr;
  const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), handle);
  if (error != std::errc{} || end != value.data() + value.size() || !handle) return nullptr;

  const HWND window = reinterpret_cast<HWND>(handle);
  DWORD pid = 0;
  if (!::GetWindowThreadProcessId(window, &pid) || pid == 0 || pid != parent_process())
    return nullptr;

  // A parent PID can be reused after the original launcher has exited.
  const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
  if (!process) return nullptr;
  const auto guard = own(process);
  FILETIME parent{}, self{}, exit{}, kernel{}, user{};
  if (!::GetProcessTimes(process, &parent, &exit, &kernel, &user) ||
      !::GetProcessTimes(::GetCurrentProcess(), &self, &exit, &kernel, &user) ||
      ::CompareFileTime(&parent, &self) > 0 || ::WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
    return nullptr;
  }
  DWORD current = 0;
  if (!::IsWindowVisible(window) || !::IsWindowEnabled(window) || ::IsIconic(window) ||
      ::GetAncestor(window, GA_ROOT) != window || !::GetWindowThreadProcessId(window, &current) ||
      current != pid)
    return nullptr;
  return window;
}

TASKDIALOGCONFIG AlertDialog::config() const {
  TASKDIALOGCONFIG dialog{};
  dialog.cbSize = sizeof(dialog);
  dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_CALLBACK_TIMER;
  if (desktop.load()) {
    if (const char* value = std::getenv("MAIOR_DESKTOP_OWNER_HWND")) {
      dialog.hwndParent = owner(value);
      if (dialog.hwndParent) dialog.dwFlags |= TDF_POSITION_RELATIVE_TO_WINDOW;
    }
  }
  dialog.pszWindowTitle = L"Atlas Maior";
  dialog.pszMainIcon = TD_WARNING_ICON;
  dialog.pszMainInstruction = title_.c_str();
  dialog.pszContent = message_.c_str();
  dialog.cButtons = static_cast<UINT>(buttons_.size());
  dialog.pButtons = buttons_.data();
  dialog.nDefaultButton = IDCANCEL;
  dialog.pfCallback = on_event;
  dialog.lpCallbackData = reinterpret_cast<LONG_PTR>(this);
  return dialog;
}

AlertAnswer AlertDialog::answer(HRESULT result, int button) const {
  // Cancellation can race with the final button notification.
  if (result != S_OK || button != kDelete || expired()) return AlertAnswer::cancel;
  return AlertAnswer::confirm;
}

}  // namespace win

void set_alert_owner_for_desktop() { win::desktop.store(true); }

AlertAnswer show_alert(const Alert& alert, std::stop_token stop) {
  if (stop.stop_requested() || alert.timeout.count() <= 0 || alert.title.empty() ||
      alert.message.empty() || alert.cancel_button.empty() || alert.confirm_button.empty()) {
    return AlertAnswer::cancel;
  }
  const win::AlertDialog dialog(alert, std::move(stop));
  const auto config = dialog.config();
  if (dialog.expired()) return AlertAnswer::cancel;
  int button = IDCANCEL;
  const HRESULT result = ::TaskDialogIndirect(&config, &button, nullptr, nullptr);
  return dialog.answer(result, button);
}

}  // namespace maior::os
