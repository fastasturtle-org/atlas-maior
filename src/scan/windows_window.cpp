// clang-format off
#include "scan/windows_map.h"
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>
// clang-format on

#include <algorithm>
#include <filesystem>

#include "scan/windows_places_paint.h"
#include "util/path_root.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;

constexpr wchar_t kApp[] = L"Atlas Maior";
constexpr wchar_t kClass[] = L"AtlasMaior.MapWindow";
constexpr wchar_t kRuntime[] =
    L"Atlas Maior could not load Microsoft Edge WebView2.\n\n"
    L"Install or repair the Evergreen WebView2 Runtime from "
    L"https://developer.microsoft.com/microsoft-edge/webview2/ and try again. "
    L"Offline, use the x64 standalone runtime installer.\n\n"
    L"The maior command works without WebView2.";
constexpr wchar_t kHelperError[] =
    L"Atlas Maior could not open this folder.\n\nCheck that the folder is readable, "
    L"maior.exe is installed next to this app, and you are using a standard user session.";

struct ShellPath {
  PWSTR value = nullptr;
  ~ShellPath() { ::CoTaskMemFree(value); }
};

void explain(const wchar_t* text) { ::MessageBoxW(nullptr, text, kApp, MB_OK | MB_ICONERROR); }

void bring_forward(HWND window) {
  ::ShowWindow(window, ::IsIconic(window) ? SW_RESTORE : SW_SHOW);
  if (!::SetForegroundWindow(window)) {
    FLASHWINFO flash{sizeof(FLASHWINFO), window, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0};
    ::FlashWindowEx(&flash);
  }
}

struct Application {
  MapWindow map;
  const wchar_t* failure = nullptr;

  void paint(HWND window, HDC dc) const {
    RECT client{};
    ::GetClientRect(window, &client);
    const auto folder = map.opening_folder();
    const bool dark = dark_appearance();
    if (!folder.empty()) {
      paint_opening(dc, client, ::GetDpiForWindow(window), dark, folder);
    } else {
      ::SetDCBrushColor(dc, window_paper(dark));
      ::FillRect(dc, &client, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
    }
  }

  void stop(HWND window, const wchar_t* message = nullptr) {
    failure = message;
    ::DestroyWindow(window);
  }

  LRESULT message(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_DEVICECHANGE) {
      if (wparam == DBT_DEVICEARRIVAL || wparam == DBT_DEVICEREMOVECOMPLETE)
        (void)map.event(message, wparam);
      return ::DefWindowProcW(window, message, wparam, lparam);
    }
    if ((message >= kSessionEvent && message <= kMaySwitch) || message == WM_TIMER) {
      switch (map.event(message, wparam)) {
        case MapWindow::Result::raise:
          bring_forward(window);
          if (!map.opening_folder().empty()) ::UpdateWindow(window);
          map.focus();
          break;
        case MapWindow::Result::close:
          stop(window);
          break;
        case MapWindow::Result::helper_error:
          stop(window, kHelperError);
          break;
        case MapWindow::Result::runtime_error:
          stop(window, kRuntime);
          break;
        case MapWindow::Result::handled:
          break;
      }
      return 0;
    }
    switch (message) {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = ::BeginPaint(window, &ps);
        paint(window, dc);
        ::EndPaint(window, &ps);
        return 0;
      }
      case WM_PRINTCLIENT:
        paint(window, reinterpret_cast<HDC>(wparam));
        return 0;
      case WM_SETTINGCHANGE:
      case WM_THEMECHANGED:
        ::InvalidateRect(window, nullptr, FALSE);
        break;
      case WM_SETFOCUS:
        map.focus();
        return 0;
      case WM_SIZE:
        map.resize();
        if (!map.opening_folder().empty()) ::InvalidateRect(window, nullptr, FALSE);
        return 0;
      case WM_MOVE:
        map.move();
        return 0;
      case WM_DPICHANGED: {
        const auto* box = reinterpret_cast<const RECT*>(lparam);
        ::SetWindowPos(window, nullptr, box->left, box->top, box->right - box->left,
                       box->bottom - box->top, SWP_NOZORDER | SWP_NOACTIVATE);
        map.resize();
        return 0;
      }
      case WM_CLOSE:
        stop(window);
        return 0;
      case WM_DESTROY:
        map.close();
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(window, message, wparam, lparam);
  }
};

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
  }
  auto* app = reinterpret_cast<Application*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!app) return ::DefWindowProcW(window, message, wparam, lparam);
  try {
    return app->message(window, message, wparam, lparam);
  } catch (...) {
    app->stop(window, kHelperError);
    return 0;
  }
}

int open_map(HINSTANCE instance, const FolderChoice& choice, const fs::path& data) {
  Application app{MapWindow(data)};
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.hInstance = instance;
  wc.lpfnWndProc = window_proc;
  wc.lpszClassName = kClass;
  wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = ::LoadIconW(instance, MAKEINTRESOURCEW(101));
  if (!::RegisterClassExW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;
  RECT work{};
  if (!::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return 1;
  const int dpi = static_cast<int>(::GetDpiForSystem());
  const int width = std::min(::MulDiv(1280, dpi, 96), static_cast<int>(work.right - work.left));
  const int height = std::min(::MulDiv(820, dpi, 96), static_cast<int>(work.bottom - work.top));
  const auto window = ::CreateWindowExW(0, kClass, kApp, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                        work.left + (work.right - work.left - width) / 2,
                                        work.top + (work.bottom - work.top - height) / 2, width,
                                        height, nullptr, nullptr, instance, &app);
  if (!window) return 1;
  if (!app.map.start(window, choice)) {
    ::DestroyWindow(window);
    MSG quit{};
    ::PeekMessageW(&quit, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE);
    explain(kHelperError);
    return 1;
  }
  MSG message{};
  BOOL result = FALSE;
  while ((result = ::GetMessageW(&message, nullptr, 0, 0)) > 0) {
    ::TranslateMessage(&message);
    ::DispatchMessageW(&message);
  }
  const bool clean = app.map.close();
  if (app.failure) explain(app.failure);
  return app.failure || result == -1 || !clean ? 1 : 0;
}

int launch(HINSTANCE instance) {
  int count = 0;
  LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &count);
  if (!argv) return 1;
  FolderChoice choice;
  if (count == 3 && std::wstring_view(argv[1]) == L"--") choice.path = argv[2];
  ::LocalFree(argv);
  if (count != 1 && (!choice.path.is_absolute() || !full_path(tree_path(choice.path.native())))) {
    explain(L"Choose a local directory, or run AtlasMaior.exe -- C:\\Work.");
    return 2;
  }
  ShellPath local;
  if (!runtime_available() ||
      FAILED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local.value)) ||
      !local.value) {
    explain(kRuntime);
    return 1;
  }
  const auto data = fs::path(local.value) / L"Atlas Maior";
  if (count != 1) return open_map(instance, choice, data);

  for (;;) {
    PlacesWindow places(data, local_places(), browse_folder);
    if (!places.create(instance, dark_appearance())) {
      explain(L"Windows could not open Places.");
      return 1;
    }
    const auto picked = places.run();
    if (!picked) return 0;
    if (open_map(instance, *picked, data) == 0) return 0;
  }
}

}  // namespace
}  // namespace maior::os::win

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
    return 1;
  int result = 1;
  try {
    result = maior::os::win::launch(instance);
  } catch (...) {
    ::MessageBoxW(nullptr, L"Atlas Maior could not open the disk map.", L"Atlas Maior",
                  MB_OK | MB_ICONERROR);
  }
  ::CoUninitialize();
  return result;
}
