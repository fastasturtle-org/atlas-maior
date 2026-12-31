#include "scan/windows_places.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <utility>

#include "scan/windows_desktop.h"
#include "scan/windows_places_paint.h"
#include "scan/windows_recent.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
using Control = PlacesWindow::Control;

HWND control(HWND parent, Control id) {
  const HWND child = ::GetDlgItem(parent, id);
  REQUIRE(child != nullptr);
  return child;
}

HWND create_hidden(PlacesWindow& window, bool dark) {
  const HWND parent = window.create(::GetModuleHandleW(nullptr), dark);
  REQUIRE(parent != nullptr);
  REQUIRE_FALSE(::IsWindowVisible(parent));
  CHECK_FALSE(window.choice());
  return parent;
}

void click(HWND parent, Control id) {
  const HWND child = control(parent, id);
  ::SendMessageW(parent, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(child));
}

struct FakePicker {
  static constexpr auto kReply = L"AtlasMaior.Test.Folder";
  std::optional<fs::path> result;
  bool called = false;

  static std::optional<fs::path> pick(HWND parent) {
    auto* reply = static_cast<FakePicker*>(::RemovePropW(parent, kReply));
    if (!reply) return std::nullopt;
    reply->called = true;
    return reply->result;
  }

  void browse(HWND parent) {
    REQUIRE(::SetPropW(parent, kReply, this));
    click(parent, Control::browse);
    if (!called) ::RemovePropW(parent, kReply);
    REQUIRE(called);
  }
};

void check_rows(HWND parent, Control id, int expected) {
  const HWND list = control(parent, id);
  CHECK(::SendMessageW(list, LB_GETCOUNT, 0, 0) == expected);
}

void enter_row(PlacesWindow& window, HWND parent, Control id, int row) {
  const HWND list = control(parent, id);
  REQUIRE(::SendMessageW(list, LB_SETCURSEL, row, 0) == row);
  REQUIRE(window.handle(MSG{.hwnd = list, .message = WM_KEYDOWN, .wParam = VK_RETURN}));
}

TEST_CASE("Windows Places offers only folder controls in the tab order") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  remember_folder(data, temp.path().native());
  PlacesWindow window(data, {{L"Home", temp.path().native(), Place::Icon::home}}, FakePicker::pick);
  const HWND parent = create_hidden(window, false);
  std::vector<int> stops;
  for (auto child = ::GetWindow(parent, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT)) {
    if (::GetWindowLongPtrW(child, GWL_STYLE) & WS_TABSTOP) stops.push_back(::GetDlgCtrlID(child));
  }
  CHECK(stops ==
        std::vector<int>{Control::browse, Control::places, Control::recents, Control::clear});
}

TEST_CASE("Windows opening paints the paper, status and folder in either appearance") {
  constexpr int width = 780, height = 400;
  BITMAPINFO info{};
  info.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                    .biWidth = width,
                    .biHeight = -height,
                    .biPlanes = 1,
                    .biBitCount = 32,
                    .biCompression = BI_RGB};
  void* bits = nullptr;
  const auto dc = ::CreateCompatibleDC(nullptr);
  REQUIRE(dc);
  const auto bitmap = ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  REQUIRE(bitmap);
  const auto previous = ::SelectObject(dc, bitmap);
  const auto* pixels = static_cast<const std::uint32_t*>(bits);
  for (bool dark : {false, true}) {
    for (int w : {width, 320}) {
      CAPTURE(dark, w);
      paint_opening(dc, {0, 0, w, height}, 144, dark, LR"(C:\Users\Example & Test\Projects)");
      ::GdiFlush();
      CHECK(::GetPixel(dc, 0, 0) == window_paper(dark));
      const auto has_ink = [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y) {
          const auto* row = pixels + y * width;
          if (std::any_of(row, row + w, [&](auto pixel) { return pixel != pixels[0]; }))
            return true;
        }
        return false;
      };
      CHECK(has_ink(0, height / 2 - 5));
      CHECK(has_ink(height / 2 + 5, height));
    }
  }
  ::SelectObject(dc, previous);
  ::DeleteObject(bitmap);
  ::DeleteDC(dc);
}

TEST_CASE("Windows Places returns to the same window on picker cancel") {
  const test::TempDir temp;
  PlacesWindow window(temp.path(), {{L"Home", temp.path().native(), Place::Icon::home}},
                      FakePicker::pick);
  const HWND parent = create_hidden(window, false);
  FakePicker{}.browse(parent);
  REQUIRE(::IsWindow(parent));
  CHECK_FALSE(::IsWindowVisible(parent));
  CHECK_FALSE(window.choice());
  check_rows(parent, Control::places, 1);
  CHECK(recent_folders(temp.path()).empty());
}

TEST_CASE("Windows Places opens the chosen folder in either appearance") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  const auto folder = temp.path() / L"Project & тест";
  REQUIRE(fs::create_directory(folder));
  for (bool dark : {false, true}) {
    CAPTURE(dark);
    PlacesWindow window(data, {{L"Home", temp.path().native(), Place::Icon::home}},
                        FakePicker::pick);
    const HWND parent = create_hidden(window, dark);
    FakePicker{folder}.browse(parent);
    REQUIRE(window.choice());
    CHECK_FALSE(::IsWindow(parent));
    CHECK(window.choice()->path == folder);
    CHECK(window.choice()->launch == WindowLaunch::picker);
    CHECK(recent_folders(data).empty());
  }
}

TEST_CASE("Windows Places opens the selected shortcut or recent folder without changing history") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  const auto drive = temp.path() / "Drive";
  const auto recent = temp.path() / "Project";
  REQUIRE(fs::create_directory(drive));
  REQUIRE(fs::create_directory(recent));
  remember_folder(data, recent.native());
  remember_folder(data, temp.path().native());
  const auto before = recent_folders(data);
  REQUIRE(before.size() == 2);
  const std::vector<Place> places{
      {L"Home", temp.path().native(), Place::Icon::home},
      {L"Drive", drive.native(), Place::Icon::drive},
  };
  for (auto [list, row] : {std::pair{Control::places, 0}, std::pair{Control::places, 1},
                           std::pair{Control::recents, 1}}) {
    PlacesWindow window(data, places, FakePicker::pick);
    const HWND parent = create_hidden(window, true);
    check_rows(parent, list, 2);
    enter_row(window, parent, list, row);
    REQUIRE(window.choice());
    CHECK_FALSE(::IsWindow(parent));
    CHECK(window.choice()->path == (list == Control::places ? places[row].path : recent.native()));
    CHECK(window.choice()->launch == WindowLaunch::picker);
    CHECK(recent_folders(data) == before);
  }
}

TEST_CASE("Windows Places can retry after an unavailable recent folder") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  remember_folder(data, (temp.path() / "Missing").native());
  PlacesWindow window(data, {{L"Home", temp.path().native(), Place::Icon::home}}, FakePicker::pick);
  const HWND parent = create_hidden(window, true);
  enter_row(window, parent, Control::recents, 0);
  REQUIRE(::IsWindow(parent));
  CHECK_FALSE(window.choice());
  check_rows(parent, Control::recents, 1);
  CHECK(recent_folders(data).size() == 1);
  FakePicker{temp.path()}.browse(parent);
  REQUIRE(window.choice());
  CHECK(window.choice()->path == temp.path());
  CHECK(window.choice()->launch == WindowLaunch::picker);
}

TEST_CASE("Windows Places ignores repeated Enter on folder rows, Clear and Browse") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  remember_folder(data, temp.path().native());
  PlacesWindow window(data, {{L"Home", temp.path().native(), Place::Icon::home}}, FakePicker::pick);
  const HWND parent = create_hidden(window, false);
  FakePicker reply{temp.path()};
  REQUIRE(::SetPropW(parent, FakePicker::kReply, &reply));
  for (auto id : {Control::places, Control::recents, Control::clear, Control::browse}) {
    const HWND child = control(parent, id);
    if (id == Control::places || id == Control::recents)
      REQUIRE(::SendMessageW(child, LB_SETCURSEL, 0, 0) == 0);
    CHECK(window.handle(
        MSG{.hwnd = child, .message = WM_KEYDOWN, .wParam = VK_RETURN, .lParam = 1L << 30}));
    REQUIRE(::IsWindow(parent));
    CHECK_FALSE(window.choice());
    check_rows(parent, Control::recents, 1);
    CHECK_FALSE(reply.called);
  }
  ::RemovePropW(parent, FakePicker::kReply);
  CHECK(recent_folders(data).size() == 1);
}

TEST_CASE("Windows Places escapes a direction override in the label but opens the exact folder") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  const auto folder = temp.path() / L"Project & \u202eabc";
  REQUIRE(fs::create_directory(folder));
  remember_folder(data, folder.native());
  PlacesWindow window(data, {{L"Home", temp.path().native(), Place::Icon::home}}, FakePicker::pick);
  const HWND parent = create_hidden(window, true);
  const HWND rows = control(parent, Control::recents);
  const auto length = ::SendMessageW(rows, LB_GETTEXTLEN, 0, 0);
  REQUIRE(length > 0);
  std::wstring label(static_cast<std::size_t>(length) + 1, L'\0');
  REQUIRE(::SendMessageW(rows, LB_GETTEXT, 0, reinterpret_cast<LPARAM>(label.data())) > 0);
  CHECK_FALSE(label.contains(L'\u202e'));
  CHECK(label.contains(L"Project & ?abc"));
  enter_row(window, parent, Control::recents, 0);
  REQUIRE(window.choice());
  CHECK(window.choice()->path == folder);
  CHECK(window.choice()->launch == WindowLaunch::picker);
  CHECK(fs::is_directory(folder));
}

TEST_CASE("Windows Places opens only the row pressed and released in the same list") {
  const test::TempDir temp;
  const auto second = temp.path() / "Projects";
  REQUIRE(fs::create_directory(second));
  PlacesWindow window(temp.path() / "App",
                      {{L"Home", temp.path().native(), Place::Icon::home},
                       {L"Projects", second.native(), Place::Icon::drive}},
                      FakePicker::pick);
  const HWND parent = create_hidden(window, false);
  const HWND list = control(parent, Control::places);
  const int height = static_cast<int>(::SendMessageW(list, LB_GETITEMHEIGHT, 0, 0));
  REQUIRE(height > 0);
  auto point = [height](int row) { return MAKELPARAM(12, row * height + height / 2); };
  // Only the hidden control receives these messages. No system input is sent.
  ::SendMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, point(0));
  ::SendMessageW(list, LB_SETCURSEL, 1, 0);
  ::SendMessageW(list, WM_LBUTTONUP, 0, point(1));
  REQUIRE_FALSE(window.choice());
  REQUIRE(::IsWindow(parent));
  ::SendMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, point(1));
  ::SendMessageW(list, WM_LBUTTONUP, 0, point(1));
  REQUIRE(window.choice());
  CHECK(window.choice()->path == second);
  CHECK(window.choice()->launch == WindowLaunch::picker);
}

TEST_CASE("Windows Places Clear removes history alone and leaves the window open") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  const auto root = temp.path() / "Example";
  test::write_text(root / "file", "intact");
  test::write_text(data / "delete-set.json", "intact");
  remember_folder(data, root.native());
  PlacesWindow window(data, {{L"Home", root.native(), Place::Icon::home}}, FakePicker::pick);
  const HWND parent = create_hidden(window, false);
  check_rows(parent, Control::recents, 1);
  click(parent, Control::clear);
  REQUIRE(::IsWindow(parent));
  CHECK_FALSE(window.choice());
  check_rows(parent, Control::places, 1);
  check_rows(parent, Control::recents, 0);
  CHECK(recent_folders(data).empty());
  CHECK(test::read_text(root / "file") == "intact");
  CHECK(test::read_text(data / "delete-set.json") == "intact");
}

}  // namespace
}  // namespace maior::os::win
