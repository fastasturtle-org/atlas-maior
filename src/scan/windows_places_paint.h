#pragma once

#include "scan/windows_places.h"

namespace maior::os::win {

struct PlacesWindow::Art {
  Art(UINT dpi, bool dark);
  ~Art();
  Art(const Art&) = delete;
  Art& operator=(const Art&) = delete;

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

}  // namespace maior::os::win
