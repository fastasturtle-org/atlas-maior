// clang-format off
#include "scan/windows_places.h"
#include <commctrl.h>
#include <dbt.h>
#include <shlobj.h>
#include <wrl.h>
// clang-format on

#include <algorithm>
#include <array>
#include <utility>

#include "removal/dialog.h"
#include "scan/windows_places_paint.h"
#include "scan/windows_recent.h"
#include "util/path_root.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kWelcome[] = L"AtlasMaior.Places";
constexpr UINT kActivateRow = WM_APP + 5;
constexpr DWORD kFrame = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;

struct ShellPath {
  PWSTR value = nullptr;
  ~ShellPath() { ::CoTaskMemFree(value); }
};

struct QuietDrives {
  DWORD previous{};
  bool ok = ::SetThreadErrorMode(::GetThreadErrorMode() | SEM_FAILCRITICALERRORS, &previous);
  ~QuietDrives() {
    if (ok) ::SetThreadErrorMode(previous, nullptr);
  }
};

Place recent_place(const std::wstring& path) {
  return {.path = path, .icon = path.size() == 3 ? Place::Icon::drive : Place::Icon::folder};
}

int hit_row(HWND list, LPARAM point) {
  const auto index = ::SendMessageW(list, LB_ITEMFROMPOINT, 0, point);
  RECT row{};
  POINT pt{static_cast<short>(LOWORD(point)), static_cast<short>(HIWORD(point))};
  if (HIWORD(index) != 0 ||
      ::SendMessageW(list, LB_GETITEMRECT, LOWORD(index), reinterpret_cast<LPARAM>(&row)) ==
          LB_ERR ||
      !::PtInRect(&row, pt))
    return -1;
  return LOWORD(index);
}

RECT window_size(int width, int height, UINT dpi) {
  RECT box{0, 0, ::MulDiv(width, dpi, 96), ::MulDiv(height, dpi, 96)};
  ::AdjustWindowRectExForDpi(&box, kFrame, FALSE, 0, dpi);
  return box;
}

}  // namespace

std::wstring display_place(std::wstring_view raw) {
  return to_wide(removal::shown_path(to_utf8(raw)));
}

std::vector<Place> local_places() {
  QuietDrives quiet;
  ShellPath profile;
  const auto found =
      ::SHGetKnownFolderPath(FOLDERID_Profile, KF_FLAG_DONT_VERIFY, nullptr, &profile.value);
  const std::wstring_view home = SUCCEEDED(found) && profile.value ? profile.value : L"";
  const auto roots = picker_places(
      home, quiet.ok ? ::GetLogicalDrives() : 0, &::GetDriveTypeW,
      [](LPCWSTR root) { return ::GetFileAttributesW(root) != INVALID_FILE_ATTRIBUTES; });
  std::array<wchar_t, MAX_PATH> system{};
  const auto count = ::GetWindowsDirectoryW(system.data(), static_cast<UINT>(system.size()));
  std::vector<Place> items;
  for (const auto& path : roots) {
    if (path == home) {
      items.push_back({L"Home", path, Place::Icon::home});
      continue;
    }
    const bool primary =
        count > 2 && count < system.size() && ::_wcsnicmp(system.data(), path.c_str(), 3) == 0;
    std::array<wchar_t, MAX_PATH> label{};
    if (!primary)
      ::GetVolumeInformationW(path.c_str(), label.data(), static_cast<DWORD>(label.size()), nullptr,
                              nullptr, nullptr, nullptr, 0);
    const auto* name = primary                                            ? L"System disk"
                       : label[0]                                         ? label.data()
                       : ::GetDriveTypeW(path.c_str()) == DRIVE_REMOVABLE ? L"Removable drive"
                                                                          : L"Local disk";
    items.push_back({name, path, Place::Icon::drive});
  }
  return items;
}

std::optional<fs::path> browse_folder(HWND parent) {
  ComPtr<IFileOpenDialog> picker;
  FILEOPENDIALOGOPTIONS flags{};
  if (SUCCEEDED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&picker))) &&
      SUCCEEDED(picker->GetOptions(&flags)) &&
      SUCCEEDED(picker->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                   FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT)) &&
      SUCCEEDED(picker->SetTitle(L"Choose a folder or drive for Atlas Maior")) &&
      SUCCEEDED(picker->SetOkButtonLabel(L"Open map"))) {
    const auto shown = picker->Show(parent);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return std::nullopt;
    ComPtr<IShellItem> item;
    ShellPath path;
    if (SUCCEEDED(shown) && SUCCEEDED(picker->GetResult(&item)) &&
        SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path.value)) && path.value)
      return fs::path(path.value);
  }
  return fs::path{};
}

PlacesWindow::PlacesWindow(fs::path data, std::vector<Place> shortcuts, Picker picker)
    : data_(std::move(data)), shortcuts_(std::move(shortcuts)), picker_(picker) {
  for (const auto& path : recent_folders(data_)) recent_.push_back(recent_place(path));
}

PlacesWindow::~PlacesWindow() {
  if (hwnd_) ::DestroyWindow(hwnd_);
}

HWND PlacesWindow::create(HINSTANCE instance, bool dark) {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.hInstance = instance;
  wc.lpfnWndProc = procedure;
  wc.lpszClassName = kWelcome;
  wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = ::LoadIconW(instance, MAKEINTRESOURCEW(101));
  if (!::RegisterClassExW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;

  RECT work{};
  if (!::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return nullptr;
  const auto box = window_size(760, 460, ::GetDpiForSystem());
  const int width = std::min(work.right - work.left, box.right - box.left);
  const int height = std::min(work.bottom - work.top, box.bottom - box.top);
  if (!::CreateWindowExW(0, kWelcome, L"Atlas Maior", kFrame,
                         work.left + (work.right - work.left - width) / 2,
                         work.top + (work.bottom - work.top - height) / 2, width, height, nullptr,
                         nullptr, instance, this))
    return nullptr;
  if (!create_children()) {
    ::DestroyWindow(hwnd_);
    return nullptr;
  }
  refresh(dark);
  return hwnd_;
}

bool PlacesWindow::create_children() {
  const auto add = [&](Control id, LPCWSTR name, LPCWSTR label, DWORD style) {
    const auto child = ::CreateWindowExW(
        0, name, label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 1, 1, hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
    return child && ::SetWindowSubclass(child, child_proc, 1, reinterpret_cast<DWORD_PTR>(this));
  };
  const DWORD list = LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL;
  if (!add(browse, WC_BUTTONW, L"Open Folder…", BS_OWNERDRAW) ||
      !add(places, WC_LISTBOXW, L"Places", list) ||
      !add(recents, WC_LISTBOXW, L"Recent Folders", list) ||
      !add(clear, WC_BUTTONW, L"Clear", BS_OWNERDRAW))
    return false;
  tip_ = ::CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                           WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT, CW_USEDEFAULT,
                           CW_USEDEFAULT, CW_USEDEFAULT, hwnd_, nullptr,
                           ::GetModuleHandleW(nullptr), nullptr);
  if (tip_) {
    ::SendMessageW(tip_, TTM_SETMAXTIPWIDTH, 0, ::MulDiv(480, ::GetDpiForWindow(hwnd_), 96));
    for (auto id : {places, recents}) {
      TOOLINFOW tool{sizeof(tool)};
      tool.hwnd = hwnd_;
      tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
      tool.uId = reinterpret_cast<UINT_PTR>(::GetDlgItem(hwnd_, id));
      tool.lpszText = LPSTR_TEXTCALLBACKW;
      ::SendMessageW(tip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
  }
  set_items(places, shortcuts_);
  set_items(recents, recent_);
  return true;
}

void PlacesWindow::set_items(Control id, const std::vector<Place>& items) {
  if (pressed_list_ == id) pressed_list_ = 0;
  if (hot_ == id) hover(0, -1);
  const auto list = ::GetDlgItem(hwnd_, id);
  ::SendMessageW(list, LB_RESETCONTENT, 0, 0);
  for (const auto& place : items) {
    const auto label = display_place(id == recents ? place.path : place.name + L", " + place.path);
    ::SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
  }
  ::ShowWindow(list, items.empty() ? SW_HIDE : SW_SHOWNA);
  if (id == recents) ::ShowWindow(::GetDlgItem(hwnd_, clear), items.empty() ? SW_HIDE : SW_SHOWNA);
  ::InvalidateRect(hwnd_, nullptr, TRUE);
}

void PlacesWindow::select_path(const fs::path& path) {
  QuietDrives quiet;
  std::error_code issue;
  if (path.is_absolute() && full_path(tree_path(path.native())) && fs::is_directory(path, issue)) {
    choice_ = FolderChoice{path, WindowLaunch::picker};
    ::DestroyWindow(hwnd_);
    return;
  }
  failed_ = true;
  ::InvalidateRect(hwnd_, nullptr, TRUE);
}

void PlacesWindow::activate(int id) {
  if (picking_ || !hwnd_) return;
  failed_ = false;
  if (id == browse) {
    picking_ = true;
    const auto folder = picker_(hwnd_);
    picking_ = false;
    if (!hwnd_) return;
    if (folder) select_path(*folder);
  } else if (id == clear) {
    clear_recent_folders(data_);
    recent_.clear();
    for (const auto& path : recent_folders(data_)) recent_.push_back(recent_place(path));
    set_items(recents, recent_);
    if (::IsWindowVisible(hwnd_)) ::SetFocus(::GetDlgItem(hwnd_, browse));
  } else if (id == places || id == recents) {
    const auto& rows = id == places ? shortcuts_ : recent_;
    const auto index = ::SendDlgItemMessageW(hwnd_, id, LB_GETCURSEL, 0, 0);
    if (index >= 0 && static_cast<std::size_t>(index) < rows.size()) select_path(rows[index].path);
  }
  if (hwnd_) ::InvalidateRect(hwnd_, nullptr, FALSE);
}

bool PlacesWindow::handle(const MSG& message) {
  if (message.message != WM_KEYDOWN) return false;
  const auto key = message.wParam;
  const auto ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
  if (key == VK_ESCAPE || (ctrl && key == 'W')) {
    ::DestroyWindow(hwnd_);
    return true;
  }
  const int id = ::GetDlgCtrlID(message.hwnd);
  const bool row = id == places || id == recents;
  if ((message.lParam & (1L << 30)) &&
      (key == VK_RETURN || (row && key == VK_SPACE) || (ctrl && key == 'O')))
    return true;
  if (ctrl && key == 'O') {
    activate(browse);
  } else if ((key == VK_RETURN || key == VK_SPACE) && row) {
    activate(id);
  } else if (key == VK_RETURN) {
    activate(id == clear ? clear : browse);
  } else {
    return false;
  }
  return true;
}

std::optional<FolderChoice> PlacesWindow::run() {
  ::ShowWindow(hwnd_, SW_SHOWNORMAL);
  ::SetFocus(::GetDlgItem(hwnd_, browse));
  ::SendMessageW(hwnd_, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
  MSG message{};
  while (hwnd_ && ::GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (handle(message) || ::IsDialogMessageW(hwnd_, &message)) continue;
    ::TranslateMessage(&message);
    ::DispatchMessageW(&message);
  }
  return choice_;
}

void PlacesWindow::hover(int id, int row) {
  if (hot_ == id && row_ == row) return;
  if (hot_) ::InvalidateRect(::GetDlgItem(hwnd_, hot_), nullptr, FALSE);
  hot_ = id;
  row_ = row;
  if (tip_) ::SendMessageW(tip_, TTM_POP, 0, 0);
  if (hot_) ::InvalidateRect(::GetDlgItem(hwnd_, hot_), nullptr, FALSE);
}

LRESULT CALLBACK PlacesWindow::child_proc(HWND child, UINT msg, WPARAM w, LPARAM l, UINT_PTR,
                                          DWORD_PTR context) {
  auto& app = *reinterpret_cast<PlacesWindow*>(context);
  const int id = ::GetDlgCtrlID(child);
  const bool list = id == places || id == recents;
  if (msg == WM_MOUSEMOVE) {
    TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, child, 0};
    ::TrackMouseEvent(&tracking);
    const int row = list ? hit_row(child, l) : -1;
    app.hover(id, row);
    if (!list || row >= 0) ::SetCursor(::LoadCursorW(nullptr, IDC_HAND));
  } else if (msg == WM_MOUSELEAVE || msg == WM_MOUSEWHEEL || msg == WM_VSCROLL) {
    if (app.hot_ == id) app.hover(0, -1);
  } else if (list && msg == WM_LBUTTONDOWN) {
    app.pressed_list_ = id;
    app.pressed_row_ = hit_row(child, l);
  } else if (list && (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE)) {
    app.pressed_list_ = 0;
  } else if (list && msg == WM_LBUTTONUP) {
    const auto row = hit_row(child, l);
    const bool click = row >= 0 && app.pressed_list_ == id && app.pressed_row_ == row;
    app.pressed_list_ = 0;
    const auto result = ::DefSubclassProc(child, msg, w, l);
    if (click && ::SendMessageW(child, LB_GETCURSEL, 0, 0) == row)
      ::SendMessageW(app.hwnd_, kActivateRow, id, row);
    return result;
  } else if (msg == WM_SETFOCUS && list && ::SendMessageW(child, LB_GETCURSEL, 0, 0) == LB_ERR) {
    ::SendMessageW(child, LB_SETCURSEL, 0, 0);
  }
  const auto result = ::DefSubclassProc(child, msg, w, l);
  if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) ::InvalidateRect(child, nullptr, FALSE);
  return result;
}

LRESULT CALLBACK PlacesWindow::procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_NCCREATE) {
    auto* app = static_cast<PlacesWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
    app->hwnd_ = window;
    ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
  }
  auto* app = reinterpret_cast<PlacesWindow*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!app) return ::DefWindowProcW(window, msg, w, l);
  try {
    const auto result = app->message(msg, w, l);
    if (msg == WM_NCDESTROY) app->hwnd_ = nullptr;
    return result;
  } catch (...) {
    ::DestroyWindow(window);
    return 0;
  }
}

LRESULT PlacesWindow::message(UINT msg, WPARAM w, LPARAM l) {
  switch (msg) {
    case WM_GETMINMAXINFO: {
      const auto box = window_size(590, 342, ::GetDpiForWindow(hwnd_));
      reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {box.right - box.left,
                                                          box.bottom - box.top};
      return 0;
    }
    case WM_SIZE:
      if (w != SIZE_MINIMIZED) layout();
      return 0;
    case WM_DPICHANGED: {
      const auto* box = reinterpret_cast<const RECT*>(l);
      ::SetWindowPos(hwnd_, nullptr, box->left, box->top, box->right - box->left,
                     box->bottom - box->top, SWP_NOZORDER | SWP_NOACTIVATE);
      refresh(dark_appearance());
      return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
      if (art_) refresh(dark_appearance());
      return 0;
    case WM_DEVICECHANGE:
      if (w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) {
        shortcuts_ = local_places();
        set_items(places, shortcuts_);
      }
      break;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      const auto dc = ::BeginPaint(hwnd_, &ps);
      if (art_) paint(dc);
      ::EndPaint(hwnd_, &ps);
      return 0;
    }
    case WM_PRINTCLIENT:
      if (art_) paint(reinterpret_cast<HDC>(w));
      return 0;
    case WM_DRAWITEM:
      if (art_) draw(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
      return TRUE;
    case WM_NOTIFY: {
      const auto* header = reinterpret_cast<const NMHDR*>(l);
      if (header->hwndFrom == tip_ && header->code == TTN_GETDISPINFOW) {
        const auto& rows = hot_ == recents ? recent_ : shortcuts_;
        if ((hot_ == recents || hot_ == places) && row_ >= 0 &&
            static_cast<std::size_t>(row_) < rows.size()) {
          tip_text_ = display_place(rows[row_].path);
          reinterpret_cast<NMTTDISPINFOW*>(l)->lpszText = tip_text_.data();
        }
      }
      break;
    }
    case WM_CTLCOLORLISTBOX:
      if (art_) {
        ::SetBkColor(reinterpret_cast<HDC>(w), art_->paper);
        return reinterpret_cast<LRESULT>(art_->background);
      }
      break;
    case WM_COMMAND:
      if (HIWORD(w) == BN_CLICKED && (LOWORD(w) == browse || LOWORD(w) == clear))
        activate(LOWORD(w));
      return 0;
    case kActivateRow:
      if ((w == places || w == recents) &&
          ::SendDlgItemMessageW(hwnd_, static_cast<int>(w), LB_GETCURSEL, 0, 0) == l)
        activate(static_cast<int>(w));
      return 0;
  }
  return ::DefWindowProcW(hwnd_, msg, w, l);
}

}  // namespace maior::os::win
