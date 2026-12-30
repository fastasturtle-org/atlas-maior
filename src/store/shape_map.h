#pragma once

#include <cstdint>
#include <vector>

#include "store/shape.h"
#include "treemap/rect.h"

namespace maior::store {

struct ShapeRect {
  std::uint32_t block = 0;
  std::uint32_t parent = kNoParent;
  std::uint32_t depth = 0;
  bool dir = false;
  treemap::Rect box;
};

// The blocks in a width x height box, squarified as the treemap; the part of a folder that the
// shape does not keep stays empty. A block under min_px on a side is left out with its children.
// Block order: a folder before its children.
[[nodiscard]] std::vector<ShapeRect> lay_out(const Shape& shape, double width, double height,
                                             double min_px = 2);

}  // namespace maior::store
