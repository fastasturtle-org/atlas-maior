#include "treemap/squarified.h"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <random>
#include <vector>

namespace maior::treemap {
namespace {

constexpr double kEpsilon = 1e-6;

std::vector<Rect> place(const std::vector<double>& sizes, Rect box) {
  std::vector<Rect> out(sizes.size());
  squarify(sizes, box, out);
  return out;
}

double overlap(const Rect& a, const Rect& b) {
  const double w = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
  const double h = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
  return w > 0 && h > 0 ? w * h : 0;
}

bool inside(const Rect& inner, const Rect& outer) {
  return inner.x >= outer.x - kEpsilon && inner.y >= outer.y - kEpsilon &&
         inner.x + inner.w <= outer.x + outer.w + kEpsilon &&
         inner.y + inner.h <= outer.y + outer.h + kEpsilon;
}

std::vector<double> random_sizes(std::uint32_t seed, std::size_t count, bool sorted) {
  std::mt19937 random(seed);
  std::vector<double> sizes(count);
  for (double& size : sizes) {
    // Heavy tail, as on a real disk, and some zeros.
    size = random() % 5 == 0 ? 0 : std::pow(10.0, (random() % 6000) / 1000.0);
  }
  if (sorted) std::ranges::sort(sizes, std::greater<>());
  return sizes;
}

TEST_CASE("one size fills the box") {
  const auto rects = place({5}, {10, 20, 300, 100});
  CHECK(rects[0] == Rect{10, 20, 300, 100});
}

TEST_CASE("two equal sizes split the long side") {
  const auto rects = place({1, 1}, {0, 0, 200, 100});
  CHECK(rects[0] == Rect{0, 0, 100, 100});
  CHECK(rects[1] == Rect{100, 0, 100, 100});
}

TEST_CASE("zero sizes and an empty box give empty rectangles") {
  CHECK(place({0, 0}, {1, 2, 30, 40})[1].area() == 0);
  CHECK(place({3, 0}, {1, 2, 30, 40})[1].area() == 0);
  CHECK(place({3, 4}, {1, 2, 0, 40})[0].area() == 0);
  CHECK(place({}, {1, 2, 30, 40}).empty());
}

TEST_CASE("properties hold on random sizes") {
  const auto seed = GENERATE(range(1U, 21U));
  const bool sorted = seed % 2 == 0;
  const std::size_t count = 1 + seed * 37 % 300;
  const Rect box{7.5, 3, 1600 - seed * 13.0, 900 - seed * 7.0};
  const auto sizes = random_sizes(seed, count, sorted);
  const auto rects = place(sizes, box);
  const double total = std::accumulate(sizes.begin(), sizes.end(), 0.0);
  INFO("seed " << seed << ", count " << count);

  double covered = 0;
  for (std::size_t i = 0; i < count; ++i) {
    CHECK(rects[i].w >= 0);
    CHECK(rects[i].h >= 0);
    CHECK(inside(rects[i], box));
    if (total > 0) {
      CHECK(rects[i].area() == Catch::Approx(sizes[i] / total * box.area()).margin(1e-6));
    }
    covered += rects[i].area();
    for (std::size_t j = i + 1; j < count; ++j) CHECK(overlap(rects[i], rects[j]) < 1e-6);
  }
  if (total > 0) CHECK(covered == Catch::Approx(box.area()));
}

TEST_CASE("rectangles of a sorted heavy tail are not thin slivers") {
  const auto sizes = random_sizes(42, 50, true);
  const auto rects = place(sizes, {0, 0, 1600, 900});
  for (std::size_t i = 0; i < 10; ++i) {
    const double ratio =
        std::max(rects[i].w, rects[i].h) / std::max(std::min(rects[i].w, rects[i].h), 1e-9);
    CHECK(ratio < 8);
  }
}

}  // namespace
}  // namespace maior::treemap
