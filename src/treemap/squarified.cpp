#include "treemap/squarified.h"

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace maior::treemap {
namespace {

// The worst aspect ratio in a row of total area `sum` along a side of length `side`.
double worst_ratio(double sum, double smallest, double largest, double side) {
  const double side2 = side * side;
  const double sum2 = sum * sum;
  return std::max(side2 * largest / sum2, sum2 / (side2 * smallest));
}

class Placer {
 public:
  Placer(std::span<const double> areas, std::span<const std::size_t> order, std::span<Rect> out)
      : areas_(areas), order_(order), out_(out) {}

  void run(Rect free) {
    std::size_t begin = 0;
    while (begin < order_.size() && area(begin) > 0) {
      const double side = std::min(free.w, free.h);
      std::size_t end = begin + 1;
      double sum = area(begin);
      double smallest = sum;
      double largest = sum;
      double worst = worst_ratio(sum, smallest, largest, side);
      for (; end < order_.size() && area(end) > 0; ++end) {
        const double next = area(end);
        const double ratio =
            worst_ratio(sum + next, std::min(smallest, next), std::max(largest, next), side);
        if (ratio > worst) break;
        sum += next;
        smallest = std::min(smallest, next);
        largest = std::max(largest, next);
        worst = ratio;
      }
      free = place_row(begin, end, sum, free, end == order_.size() || area(end) <= 0);
      begin = end;
    }
    for (; begin < order_.size(); ++begin) out_[order_[begin]] = Rect{free.x, free.y, 0, 0};
  }

 private:
  [[nodiscard]] double area(std::size_t k) const { return areas_[order_[k]]; }

  // A row fills a strip along the shorter side of the free box; returns what is left. The last
  // row takes the whole free box, so rounding leaves no gap at the far edge.
  Rect place_row(std::size_t begin, std::size_t end, double sum, Rect free, bool last) {
    const bool column = free.w >= free.h;
    const double length = column ? free.h : free.w;
    double thickness = sum / length;
    if (last) thickness = column ? free.w : free.h;
    double offset = 0;
    for (std::size_t k = begin; k < end; ++k) {
      const double extent = k + 1 == end ? length - offset : area(k) / thickness;
      out_[order_[k]] = column ? Rect{free.x, free.y + offset, thickness, extent}
                               : Rect{free.x + offset, free.y, extent, thickness};
      offset += extent;
    }
    if (column) return Rect{free.x + thickness, free.y, free.w - thickness, free.h};
    return Rect{free.x, free.y + thickness, free.w, free.h - thickness};
  }

  std::span<const double> areas_;
  std::span<const std::size_t> order_;
  std::span<Rect> out_;
};

}  // namespace

void squarify(std::span<const double> sizes, Rect box, std::span<Rect> out) {
  const double total = std::accumulate(sizes.begin(), sizes.end(), 0.0);
  if (total <= 0 || box.w <= 0 || box.h <= 0) {
    std::ranges::fill(out, Rect{box.x, box.y, 0, 0});
    return;
  }
  const double scale = box.area() / total;
  std::vector<double> areas(sizes.size());
  std::ranges::transform(sizes, areas.begin(), [scale](double size) { return size * scale; });
  std::vector<std::size_t> order(sizes.size());
  std::iota(order.begin(), order.end(), 0);
  if (!std::ranges::is_sorted(sizes, std::greater<>())) {
    std::ranges::stable_sort(order, std::greater<>(), [&](std::size_t i) { return sizes[i]; });
  }
  Placer(areas, order, out).run(box);
}

}  // namespace maior::treemap
