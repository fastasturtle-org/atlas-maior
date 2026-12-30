#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "api/backend.h"
#include "api/message.h"
#include "util/json.h"

namespace maior::api {

// GET /api/v1/rules and /rules/groups, optionally scoped to a folder.
[[nodiscard]] std::string rules_body(const RulesState& state, const ReadyScan* scan,
                                     tree::NodeRef folder = tree::kRoot);

struct PlacesQuery {
  tree::NodeRef folder = tree::kRoot;  // only places at or inside it
  std::uint64_t offset = 0;
  std::uint64_t limit = 100;
  std::string_view group;  // empty: all
};

// GET /api/v1/rules/places lists every matched node in the selected scope.
[[nodiscard]] std::string places_body(const RulesState& state, const ReadyScan& scan,
                                      const PlacesQuery& query);

// "title", and "untitled": true for a rule without a title of its own.
void write_rule_title(JsonWriter& w, const rules::Rule& rule);

// The object of a named place: name, key, total, places, family and unit; with `probe`, also the
// fact of its probe (the node and resolve answers).
void write_entity(JsonWriter& w, const rules::Entities& entities, const rules::NamedPlace& place,
                  bool probe);

// "rule", "title" and "label" of a place, in an object that the caller opens.
void write_place_rule_fields(JsonWriter& w, const rules::CompiledRule& rule);

// The rule fields of a node in `node` and `resolve`.
void write_node_rules(JsonWriter& w, const RulesState* state, const ReadyScan& scan,
                      tree::NodeRef node);

[[nodiscard]] Response rules_refused(const RulesRefusal& refusal);

}  // namespace maior::api
