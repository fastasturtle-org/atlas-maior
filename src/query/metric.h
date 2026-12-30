#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "tree/tree.h"

namespace maior::query {

// What the area of a block and the order of children follow. files: the number of files in the
// subtree; a file counts 1.
enum class Metric : std::uint8_t { allocated, logical, files };

[[nodiscard]] std::uint64_t metric_value(const tree::Tree& tree, tree::NodeRef node, Metric metric);

[[nodiscard]] std::optional<Metric> parse_metric(std::string_view name);

}  // namespace maior::query
