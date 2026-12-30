#include "store/shape_map.h"

#include <optional>

#include "treemap/squarified.h"

namespace maior::store {

std::vector<ShapeRect> lay_out(const Shape& shape, double width, double height, double min_px) {
  const auto count = shape.blocks.size();
  std::vector<ShapeRect> rects;
  if (count == 0 || width <= 0 || height <= 0) return rects;
  std::vector<std::vector<std::uint32_t>> children(count);
  for (std::uint32_t i = 1; i < count; ++i) children[shape.blocks[i].parent].push_back(i);
  std::vector<std::optional<ShapeRect>> placed(count);
  placed[0] = ShapeRect{.dir = true, .box = {0, 0, width, height}};
  std::vector<double> sizes;
  std::vector<treemap::Rect> boxes;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (!placed[i]) continue;
    const ShapeRect& rect = *placed[i];
    rects.push_back(rect);
    const auto& kids = children[i];
    if (kids.empty()) continue;
    sizes.clear();
    double kept = 0;
    for (const auto kid : kids) {
      sizes.push_back(static_cast<double>(shape.blocks[kid].size));
      kept += sizes.back();
    }
    const double rest = static_cast<double>(shape.blocks[i].size) - kept;
    if (rest > 0) sizes.push_back(rest);
    boxes.resize(sizes.size());
    treemap::squarify(sizes, rect.box, boxes);
    for (std::size_t k = 0; k < kids.size(); ++k) {
      if (boxes[k].w < min_px || boxes[k].h < min_px) continue;
      placed[kids[k]] = ShapeRect{.block = kids[k],
                                  .parent = i,
                                  .depth = rect.depth + 1,
                                  .dir = shape.blocks[kids[k]].dir,
                                  .box = boxes[k]};
    }
  }
  return rects;
}

}  // namespace maior::store
