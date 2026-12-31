#pragma once

#include "scan/windows_places.h"

namespace maior::os::win {

// The native Places picker and the first frame of the map share the same paper and type.
struct WindowArt {
  WindowArt(UINT dpi, bool dark);
  ~WindowArt();
  WindowArt(const WindowArt&) = delete;
  WindowArt& operator=(const WindowArt&) = delete;

  int px(int value) const { return ::MulDiv(value, static_cast<int>(dpi), 96); }
  UINT dpi;
  bool dark;
  COLORREF paper, ink, muted, rule, faint, hover, pressed, accent;
  HFONT brand, numeral, section, label, name, path, glyph, small_glyph;
  HBRUSH background;
  int margin = 0;
  int gap = 0;
  int banner = 0;
};

[[nodiscard]] COLORREF window_paper(bool dark);
void paint_opening(HDC dc, RECT client, UINT dpi, bool dark, std::wstring_view folder);

}  // namespace maior::os::win
