#pragma once

#include "scan/windows_webview.h"

namespace maior::os::win {

class MapWindow {
 public:
  using Places = std::vector<Place> (*)();
  enum class Result { handled, raise, close, helper_error, runtime_error };

  explicit MapWindow(std::filesystem::path data, Places places = local_places,
                     PlacesWindow::Picker picker = browse_folder,
                     WindowHelper::Spawn spawn = start_window_helper);
  ~MapWindow();
  [[nodiscard]] bool start(HWND window, const FolderChoice& choice);
  [[nodiscard]] Result event(UINT message, WPARAM id);
  void resize();
  void move();
  void focus();
  bool close();
  // Only for the initial launch. A replacement keeps the current map on screen.
  [[nodiscard]] std::wstring_view opening_folder() const;
  [[nodiscard]] ICoreWebView2* page() const;
  [[nodiscard]] ICoreWebView2* pending_page() const;
  [[nodiscard]] bool draining() const { return !retiring_.empty(); }

 private:
  struct Session;
  bool prepare(const std::filesystem::path& folder, WindowLaunch launch);
  Result on_session(Session& session);
  Result fail(Result problem);
  Result commit();
  void update_title();
  void choose(HomeAction action);
  void retire(std::unique_ptr<Session> session);
  void collect();
  void publish(HomeSnapshot::State state = HomeSnapshot::State::idle);
  void show_root();

  HWND window_ = nullptr;
  std::filesystem::path data_;
  Places places_;
  PlacesWindow::Picker picker_;
  WindowHelper::Spawn spawn_;
  UINT_PTR last_id_ = 0;
  std::uint64_t generation_ = 0;
  bool busy_ = false;
  bool clean_ = true;
  std::unique_ptr<Session> current_;
  std::unique_ptr<Session> pending_;
  std::vector<std::unique_ptr<Session>> retiring_;
};

}  // namespace maior::os::win
