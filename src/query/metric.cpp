#include "query/metric.h"

namespace maior::query {

std::uint64_t metric_value(const tree::Tree& tree, tree::NodeRef node, Metric metric) {
  switch (metric) {
    case Metric::allocated:
      return tree.allocated(node);
    case Metric::logical:
      return tree.logical(node);
    case Metric::files:
      return tree.files(node);
  }
  return 0;
}

std::optional<Metric> parse_metric(std::string_view name) {
  if (name == "allocated") return Metric::allocated;
  if (name == "logical") return Metric::logical;
  if (name == "files") return Metric::files;
  return std::nullopt;
}

}  // namespace maior::query
