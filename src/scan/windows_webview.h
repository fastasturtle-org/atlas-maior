#pragma once

// clang-format off
#include "scan/windows_home.h"
#include <wrl.h>
#include <WebView2.h>
// clang-format on

#include <memory>

namespace maior::os::win {

[[nodiscard]] bool runtime_available();

class MapView final : public std::enable_shared_from_this<MapView> {
 public:
  enum class Check { waiting, ready, failed };
  explicit MapView(HWND window, UINT_PTR id = 0, bool visible = true)
      : window_(window), id_(id), visible_(visible) {}
  ~MapView() { close(); }
  [[nodiscard]] bool start(const std::filesystem::path& data, std::string url);
  void resize();
  void move();
  void focus();
  void show();
  void close();
  void publish(HomeSnapshot snapshot);
  void home();
  void resume();
  [[nodiscard]] std::optional<HomeAction> take_action();
  void check_ready();
  void check_switch(UINT_PTR candidate);
  [[nodiscard]] std::optional<Check> take_check(UINT_PTR candidate);
  [[nodiscard]] bool loaded() const { return loaded_.has_value(); }
  [[nodiscard]] bool remote() const { return loaded_ == PageSource::ssh; }

  [[nodiscard]] ICoreWebView2* page() const { return view_.Get(); }

 private:
  bool create_controller(ICoreWebView2Environment* environment);
  bool configure(ICoreWebView2Controller* controller);
  HRESULT navigate(ICoreWebView2NavigationStartingEventArgs* args);
  void choose(HomeAction action, std::string_view path);
  [[nodiscard]] std::optional<PageSource> trusted_source() const;
  void check(const wchar_t* code, UINT message, UINT_PTR candidate);
  void fail();

  HWND window_;
  const UINT_PTR id_;
  bool visible_;
  std::optional<PageSource> loaded_;
  HomeSnapshot snapshot_;
  std::optional<HomeAction> action_;
  UINT_PTR checked_id_ = 0;
  std::optional<Check> checked_;
  std::string origin_;
  std::wstring startup_url_;
  Microsoft::WRL::ComPtr<ICoreWebView2Environment10> environment_;
  Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
  Microsoft::WRL::ComPtr<ICoreWebView2> view_;
};

}  // namespace maior::os::win
