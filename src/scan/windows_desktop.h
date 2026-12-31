#pragma once

#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "scan/os.h"
#include "scan/windows_desktop_process.h"
#include "scan/windows_util.h"

namespace maior::os::win {

inline constexpr UINT kSessionEvent = WM_APP + 1;
inline constexpr UINT kViewReady = WM_APP + 2;
inline constexpr UINT kViewFailed = WM_APP + 3;
inline constexpr UINT kOpenPlaces = WM_APP + 4;
inline constexpr UINT kPlaceChosen = WM_APP + 5;
inline constexpr UINT kMapReady = WM_APP + 6;
inline constexpr UINT kMaySwitch = WM_APP + 7;

struct WindowEvent {
  enum class Kind { ready, reused, focus, closed } kind;
  std::string root;
  std::string url;
};

[[nodiscard]] std::optional<std::string> startup_origin(std::string_view url);
enum class PageSource { local, ssh };
[[nodiscard]] std::optional<PageSource> page_source(std::string_view origin, std::string_view url);
[[nodiscard]] std::optional<WindowEvent> startup_event(std::string_view text,
                                                       std::string_view root);

[[nodiscard]] std::vector<std::wstring> picker_places(std::wstring_view profile, DWORD drives,
                                                      FunctionRef<UINT(LPCWSTR)> type,
                                                      FunctionRef<bool(LPCWSTR)> ready);

enum class WindowLaunch { command, picker };

[[nodiscard]] std::vector<std::string> window_arguments(const std::string& program,
                                                        const std::string& root,
                                                        WindowLaunch launch);

class WindowHelper {
 public:
  using Spawn = std::function<decltype(start_window_helper)>;
  explicit WindowHelper(UINT_PTR id = 0) : id_(id) {}
  WindowHelper(const WindowHelper&) = delete;
  WindowHelper& operator=(const WindowHelper&) = delete;
  ~WindowHelper();

  [[nodiscard]] bool start(HWND parent, const std::string& root, WindowLaunch launch,
                           const Spawn& spawn = start_window_helper);
  [[nodiscard]] std::optional<WindowEvent> next();
  [[nodiscard]] bool running() const;
  void request_close();
  [[nodiscard]] bool finished();
  bool close();

 private:
  void monitor(std::stop_token stop, HWND parent, std::string_view root);
  void read(std::stop_token stop, HWND parent, std::string_view root, const Fd& output);
  void post(HWND parent, WindowEvent event);
  [[nodiscard]] bool wait_for_exit() const;

  const UINT_PTR id_;
  Fd process_;
  Fd input_;
  std::mutex mutex_;
  Fd output_;  // Handed to the reader once spawn returns.
  std::deque<WindowEvent> events_;
  bool clean_ = false;  // Written by the reader, inspected only after joining it.
  std::jthread reader_;
};

}  // namespace maior::os::win
