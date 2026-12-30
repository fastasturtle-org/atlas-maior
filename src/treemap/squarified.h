#pragma once

#include <span>

#include "treemap/rect.h"

namespace maior::treemap {

// Splits a box into one rectangle for each size, with areas in proportion to the sizes. out has
// the size of sizes; out[i] belongs to sizes[i]. A size of 0 gets an empty rectangle.
//
// Bruls, Huizing, van Wijk (2000): rows along the shorter side, each row grown while the worst
// aspect ratio in it gets better. Fastest when the sizes come largest first.
void squarify(std::span<const double> sizes, Rect box, std::span<Rect> out);

}  // namespace maior::treemap
