// clang-format off
#include "scan/windows_places_paint.h"
#include <dwmapi.h>
#include <uxtheme.h>
// clang-format on

#include <algorithm>
#include <array>

namespace maior::os::win {
namespace {

COLORREF blend(COLORREF a, COLORREF b, int percent) {
  const auto channel = [percent](int x, int y) { return x + (y - x) * percent / 100; };
  return RGB(channel(GetRValue(a), GetRValue(b)), channel(GetGValue(a), GetGValue(b)),
             channel(GetBValue(a), GetBValue(b)));
}

void fill(HDC dc, RECT rect, COLORREF colour) {
  ::SetDCBrushColor(dc, colour);
  ::FillRect(dc, &rect, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
}

void text(HDC dc, RECT rect, HFONT font, COLORREF colour, std::wstring_view value,
          UINT flags = DT_END_ELLIPSIS) {
  ::SetBkMode(dc, TRANSPARENT);
  ::SetTextColor(dc, colour);
  const auto previous = ::SelectObject(dc, font);
  ::DrawTextW(dc, value.data(), static_cast<int>(value.size()), &rect,
              DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | flags);
  ::SelectObject(dc, previous);
}

// Keep the drive and as much of the final component as possible.
void recent_path(HDC dc, RECT box, HFONT font, COLORREF ink, COLORREF parent,
                 std::wstring_view path) {
  const auto previous = ::SelectObject(dc, font);
  const auto measure = [&](std::wstring_view part) {
    SIZE size{};
    ::GetTextExtentPoint32W(dc, part.data(), static_cast<int>(part.size()), &size);
    return size.cx;
  };
  auto label = display_place(path);
  const auto available = box.right - box.left;
  if (measure(label) > available && label.size() > 4) {
    const auto drive = label.substr(0, 3);
    const auto leaf = label.find_last_of(L'\\');
    if (leaf > 2 && leaf != label.npos) {
      // Prefer whole directory names, starting with the nearest parent.
      auto tail = leaf;
      while (tail > 3) {
        const auto boundary = label.find_last_of(L'\\', tail - 1);
        if (boundary <= 2 || measure(drive + L"…" + label.substr(boundary)) > available) break;
        tail = boundary;
      }
      auto head = drive.size();
      while (head < tail) {
        const auto boundary = label.find(L'\\', head);
        if (boundary >= tail ||
            measure(label.substr(0, boundary + 1) + L"…" + label.substr(tail)) > available)
          break;
        head = boundary + 1;
      }
      label = label.substr(0, head) + L"…" + label.substr(tail);
    }
    if (measure(label) > available) {
      const auto start = label.find_last_of(L'\\') + 1;
      const auto compact = [&](std::size_t count) {
        auto left = start + (count + 1) / 2;
        auto right = label.size() - count / 2;
        if (IS_LOW_SURROGATE(label[left])) --left;
        if (right < label.size() && IS_LOW_SURROGATE(label[right])) ++right;
        return label.substr(0, left) + L"…" + label.substr(right);
      };
      std::size_t low = 0;
      auto high = label.size() - start - 1;
      while (low < high) {
        const auto count = (low + high + 1) / 2;
        if (measure(compact(count)) <= available)
          low = count;
        else
          high = count - 1;
      }
      label = compact(low);
    }
  }
  const auto slash = label.find_last_of(L'\\');
  if (slash != label.npos && slash + 1 < label.size()) {
    const auto prefix = std::wstring_view(label).substr(0, slash + 1);
    text(dc, box, font, parent, prefix, 0);
    box.left += measure(prefix);
    label.erase(0, prefix.size());
  }
  text(dc, box, font, ink, label, 0);
  ::SelectObject(dc, previous);
}

void focus(HDC dc, RECT rect, COLORREF ink) {
  ::SetDCBrushColor(dc, ink);
  ::FrameRect(dc, &rect, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
}

void button(HDC dc, RECT rect, COLORREF colour, int radius) {
  ::SetDCBrushColor(dc, colour);
  const auto old_fill = ::SelectObject(dc, ::GetStockObject(DC_BRUSH));
  const auto old_pen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
  ::RoundRect(dc, rect.left, rect.top, rect.right + 1, rect.bottom + 1, radius, radius);
  ::SelectObject(dc, old_pen);
  ::SelectObject(dc, old_fill);
}

bool high_contrast() {
  HIGHCONTRASTW contrast{sizeof(contrast)};
  return ::SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
         (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF paper_colour(bool dark, bool high) {
  if (high) return ::GetSysColor(COLOR_WINDOW);
  return dark ? RGB(18, 31, 41) : RGB(247, 244, 235);
}

HICON ship(int size) {
  return static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
                                         IMAGE_ICON, size, size, LR_SHARED));
}

}  // namespace

bool dark_appearance() {
  DWORD light = 1;
  DWORD size = sizeof(light);
  ::RegGetValueW(HKEY_CURRENT_USER,
                 LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
  return !light;
}

COLORREF window_paper(bool dark) { return paper_colour(dark, high_contrast()); }

WindowArt::WindowArt(UINT resolution, bool night) : dpi(resolution), dark(night) {
  const bool high = high_contrast();
  paper = paper_colour(dark, high);
  ink = dark ? RGB(244, 242, 232) : RGB(38, 57, 67);
  accent = dark ? RGB(255, 143, 133) : RGB(170, 35, 44);
  if (high) {
    ink = ::GetSysColor(COLOR_WINDOWTEXT);
    accent = ink;
  }
  muted = high ? ink : blend(paper, ink, 76);
  rule = high ? ink : blend(paper, ink, 37);
  faint = high ? ink : blend(paper, ink, 15);
  hover = blend(paper, ink, 8);
  pressed = blend(paper, ink, 16);
  background = ::CreateSolidBrush(paper);

  const auto font = [&](int height, LPCWSTR face, bool italic = false) {
    return ::CreateFontW(-px(height), 0, 0, 0, FW_NORMAL, italic, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, face);
  };
  brand = font(36, L"Georgia", true);
  label = font(15, L"Segoe UI Semibold");
  section = font(12, L"Segoe UI Semibold");
  numeral = font(18, L"Georgia");
  name = font(19, L"Georgia");
  path = font(13, L"Segoe UI");
  glyph = font(19, L"Segoe MDL2 Assets");
  small_glyph = font(15, L"Segoe MDL2 Assets");
}

WindowArt::~WindowArt() {
  for (auto handle : {brand, label, section, numeral, name, path, glyph, small_glyph})
    ::DeleteObject(handle);
  ::DeleteObject(background);
}

void paint_opening(HDC dc, RECT client, UINT dpi, bool dark, std::wstring_view folder) {
  const WindowArt a(dpi, dark);
  fill(dc, client, a.paper);
  const auto px = [&](int v) { return a.px(v); };
  const int width = std::min<int>(px(448), client.right - px(40));
  if (width <= 0) return;
  const int left = (client.right - width) / 2;
  const int right = left + width;
  const int y = client.bottom / 2;
  const bool compact = width < px(380) || client.bottom < px(160);
  const int size = px(compact ? 36 : 54);
  const auto icon = width >= px(180) ? ship(size) : nullptr;
  if (icon) ::DrawIconEx(dc, left, y - size - px(14), icon, size, size, 0, nullptr, DI_NORMAL);
  const int caption = icon ? left + size + px(12) : left;
  if (!compact) {
    text(dc, {caption, y - size - px(14), right - px(118), y - px(14)}, a.brand, a.ink,
         L"Atlas Maior");
  }
  fill(dc, {left, y, right, y + px(2)}, a.ink);
  text(dc, {caption, y - px(52), right, y - px(18)}, a.label, a.muted, L"Opening map…",
       compact ? DT_END_ELLIPSIS : DT_RIGHT | DT_END_ELLIPSIS);
  recent_path(dc, {left, y + px(8), right, y + px(46)}, a.name, a.ink, a.muted, folder);
}

void PlacesWindow::refresh(bool dark) {
  art_ = std::make_unique<WindowArt>(::GetDpiForWindow(hwnd_), dark);
  const BOOL prefer_dark = dark;
  ::DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &prefer_dark, sizeof(prefer_dark));
  for (auto id : {places, recents}) {
    ::SetWindowTheme(::GetDlgItem(hwnd_, id), dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
  }
  icon_ = ship(art_->px(54));
  layout();
}

void PlacesWindow::layout() {
  if (!art_) return;
  auto& a = *art_;
  const auto px = [&](int v) { return a.px(v); };
  RECT area{};
  ::GetClientRect(hwnd_, &area);
  const int w = area.right;
  const int h = area.bottom;
  if (!w || !h) return;
  const bool narrow = w < px(680);
  const bool short_view = h < px(440);
  const int margin = a.margin = px(narrow ? 18 : 30);
  const int gap = a.gap = px(narrow ? 13 : 22);
  const int center = w / 2;
  const int right = center + gap;
  const int col = center - gap - margin;
  const int top = a.banner = px(short_view ? 66 : 88);
  const int start = top + px(short_view ? 42 : 53);
  const int available = h - start - px(short_view ? 12 : 20);

  const auto move = [&](int id, int x, int y, int width, int height) {
    ::MoveWindow(::GetDlgItem(hwnd_, id), x, y, std::max(1, width), std::max(1, height), TRUE);
  };
  const int open_width = px(164);
  move(browse, w - margin - open_width, (top - px(39)) / 2, open_width, px(39));
  move(clear, w - margin - px(54), start - px(34), px(54), px(30));
  for (auto id : {places, recents}) {
    const int normal = id == recents ? 46 : short_view ? 54 : 62;
    const int count = std::max(1, (available + px(7)) / px(normal));
    const auto height = std::clamp(available / count, px(normal - 6), px(normal + 5));
    ::SendDlgItemMessageW(hwnd_, id, LB_SETITEMHEIGHT, 0, height);
    move(id, id == places ? margin : right, start, col, std::min(count * height, available));
  }
  ::InvalidateRect(hwnd_, nullptr, TRUE);
}

void PlacesWindow::paint(HDC dc) {
  RECT r{};
  ::GetClientRect(hwnd_, &r);
  const auto& a = *art_;
  const auto px = [&](int v) { return a.px(v); };
  fill(dc, r, a.paper);
  const int l = a.margin;
  const int right = r.right - l;
  const int mid = r.right / 2;
  const int top = a.banner;
  const int header = top + px(top < px(80) ? 42 : 53);
  const int pic = px(top < px(80) ? 44 : 54);
  if (icon_) ::DrawIconEx(dc, l, (top - pic) / 2, icon_, pic, pic, 0, nullptr, DI_NORMAL);
  text(dc, {l + pic + px(13), 0, right - px(168), failed_ ? top - px(21) : top}, a.brand, a.ink,
       L"Atlas Maior");
  fill(dc, {l, top, right, top + px(2)}, a.ink);
  fill(dc, {mid, top + px(16), mid + 1, r.bottom - px(16)}, a.rule);
  const auto column = [&](int x, int edge, LPCWSTR number, LPCWSTR title, int space) {
    const int label_top = header - px(39);
    text(dc, {x, label_top, x + px(23), header}, a.numeral, a.ink, number);
    const int previous = ::SetTextCharacterExtra(dc, px(1));
    text(dc, {x + px(27), label_top + px(1), edge - space, header}, a.section, a.muted, title);
    ::SetTextCharacterExtra(dc, previous);
    fill(dc, {x, header - 1, edge, header}, a.rule);
  };
  column(l, mid - a.gap, L"I", L"PLACES", 0);
  column(mid + a.gap, right, L"II", L"RECENT FOLDERS", recent_.empty() ? 0 : px(54));
  if (recent_.empty()) {
    text(dc, {mid + a.gap, header + px(6), right, header + px(50)}, a.path, a.muted,
         L"Folders you open will appear here.");
  }
  if (failed_) {
    text(dc, {l + pic + px(14), top - px(25), right - px(169), top - px(2)}, a.path, a.accent,
         L"Folder unavailable. Choose another.");
  }
}

void PlacesWindow::draw(const DRAWITEMSTRUCT& item) {
  const auto& a = *art_;
  const auto px = [&](int v) { return a.px(v); };
  HDC dc = item.hDC;
  auto r = item.rcItem;
  const auto id = item.CtlID;
  const bool hovered = hot_ == static_cast<int>(id);
  const bool focused = (item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT);
  const bool pressed = (item.itemState & ODS_SELECTED) != 0;
  if (id == browse || id == clear) {
    fill(dc, r, a.paper);
    if (id == browse) {
      button(dc, r, pressed ? a.muted : hovered ? blend(a.ink, a.paper, 13) : a.ink, px(8));
      text(dc, {px(16), 0, px(39), r.bottom}, a.glyph, a.paper, L"\uF12B", DT_CENTER);
      text(dc, {px(46), 0, r.right - px(10), r.bottom}, a.label, a.paper, L"Open Folder…");
    } else {
      if (hovered || pressed) button(dc, r, pressed ? a.pressed : a.hover, px(7));
      text(dc, r, a.path, a.ink, L"Clear", DT_CENTER);
    }
    if (focused) {
      ::InflateRect(&r, -px(3), -px(3));
      focus(dc, r, id == browse ? a.paper : a.ink);
    }
    return;
  }
  const auto& rows = id == places ? shortcuts_ : recent_;
  if (item.itemID >= rows.size()) return;
  const auto& place = rows[item.itemID];
  const bool hot = hovered && static_cast<int>(item.itemID) == row_;
  const bool current = pressed && ::GetFocus() == item.hwndItem;
  fill(dc, r, current ? a.pressed : hot ? a.hover : a.paper);
  fill(dc, {r.left, r.bottom - 1, r.right, r.bottom}, a.faint);
  const int center = (r.bottom + r.top) / 2;
  const auto glyph = place.icon == Place::Icon::home    ? L"\uE80F"
                     : place.icon == Place::Icon::drive ? L"\uEDA2"
                                                        : L"\uF12B";
  text(dc, {r.left + px(5), r.top, r.left + px(35), r.bottom}, a.glyph, a.ink, glyph, DT_CENTER);
  const int left = r.left + px(43);
  const int end = r.right - px(30);
  if (id == recents) {
    recent_path(dc, {left, r.top, end, r.bottom}, a.numeral, a.ink, a.muted, place.path);
  } else {
    text(dc, {left, center - px(21), end, center + px(3)}, a.name, a.ink,
         display_place(place.name));
    text(dc, {left, center + px(2), end, center + px(21)}, a.path, a.muted,
         display_place(place.path), DT_PATH_ELLIPSIS | DT_END_ELLIPSIS);
  }
  if (current || hot)
    text(dc, {end, r.top, r.right - px(3), r.bottom}, a.small_glyph, a.ink, L"\uE72A", DT_CENTER);
  if (focused) focus(dc, r, a.ink);
}

}  // namespace maior::os::win
