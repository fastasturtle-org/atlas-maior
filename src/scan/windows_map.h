#pragma once

#include "scan/windows_webview.h"

namespace maior::os::win {

class MapWindow {
 public:
  using Places = std::vector<Place> (*)();
  enum class Result { handled, raise, close, helper_error, runtime_error };

  explicit MapWindow(std::filesystem::path data, Places places = local_places,
                     PlacesWindow::Picker picker = browse_folder);
  ~MapWindow();
  [[nodiscard]] bool start(HWND window, const FolderChoice& choice);
  [[nodiscard]] Result event(UINT message, WPARAM id);
  void resize();
  void move();
  void focus();
  bool close();
  [[nodiscard]] ICoreWebView2* page() const;

 private:
  struct Session;
  bool prepare(const std::filesystem::path& folder, WindowLaunch launch);
  Result on_session(Session& session);
  Result fail(Result problem);
  Result commit();
  void choose(HomeAction action);
  bool discard();
  void publish(HomeSnapshot::State state = HomeSnapshot::State::idle);
  void show_root();

  HWND window_ = nullptr;
  std::filesystem::path data_;
  Places places_;
  PlacesWindow::Picker picker_;
  UINT_PTR last_id_ = 0;
  std::uint64_t generation_ = 0;
  bool busy_ = false;
  bool clean_ = true;
  std::unique_ptr<Session> current_;
  std::unique_ptr<Session> pending_;
};

}  // namespace maior::os::win
