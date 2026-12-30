#pragma once

namespace maior::treemap {

struct Rect {
  double x = 0;
  double y = 0;
  double w = 0;
  double h = 0;

  [[nodiscard]] double area() const { return w * h; }
  bool operator==(const Rect&) const = default;
};

}  // namespace maior::treemap
