#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "api/backend.h"
#include "query/breakdown.h"
#include "query/node.h"
#include "query/treemap.h"

namespace maior::api {

// The rules behind the annotations of a response: matched for its tree with the current rules
// and settings, and the rules revision then.
struct RulesStamp {
  bool ready = false;
  std::uint64_t revision = 0;
};

// The rects and chain members of a treemap that are places, and the rules of those places.
struct MapPlaces {
  std::vector<std::pair<tree::NodeRef, std::uint32_t>> nodes;  // node → index in `rules`
  std::vector<const rules::CompiledRule*> rules;
};

// What a treemap response has of the rules: the stamp and visible places.
struct MapRules {
  std::optional<RulesStamp> stamp;
  std::optional<MapPlaces> places;
  // With places: the named places among them (`entities=1`); null for none yet.
  bool entities = false;
  const rules::Entities* named = nullptr;
};

// One binary search per rect and chain member; nothing per node of the tree.
[[nodiscard]] MapPlaces map_places(const rules::Index& index, const query::TreemapResult& result);

// A map of only the delete set: its revision, and the members without a rect of their own.
struct MapSet {
  std::uint64_t revision = 0;
  std::uint64_t hidden = 0;
  std::uint64_t hidden_allocated = 0;
};

// GET /api/v1/node and /resolve, for a node in this scan.
[[nodiscard]] std::string node_body(const ReadyScan& scan, tree::NodeRef node,
                                    const Backend& backend);
// GET /api/v1/children.
[[nodiscard]] std::string children_body(const ReadyScan& scan, tree::NodeRef node,
                                        const query::ChildrenPage& page, const Backend& backend);
// GET /api/v1/treemap.
[[nodiscard]] std::string treemap_body(const ReadyScan& scan, tree::NodeRef node,
                                       const query::TreemapRequest& map,
                                       const query::TreemapResult& result,
                                       const MapRules& rules = {},
                                       const std::optional<MapSet>& set = std::nullopt);
// GET /api/v1/breakdown.
[[nodiscard]] std::string breakdown_body(const ReadyScan& scan, tree::NodeRef node,
                                         const query::Breakdown& sums,
                                         const query::AgeBreakdown& ages);
// GET /api/v1/groups.
[[nodiscard]] std::string groups_body();

}  // namespace maior::api
