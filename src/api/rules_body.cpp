#include "api/rules_body.h"

#include <algorithm>
#include <optional>
#include <vector>

#include "api/json_body.h"
#include "rules/scope.h"

namespace maior::api {
namespace {

using tree::NodeRef;

void write_error(JsonWriter& w, const rules::LoadError& error) {
  w.begin_object();
  w.string("file", error.file);
  w.integer("line", error.line);
  w.integer("column", error.column);
  w.string("key", error.key);
  w.string("message", error.message);
  w.end_object();
}

// "entity" and "probe" of a rule object.
void write_entity_fields(JsonWriter& w, const rules::Rule& rule) {
  w.boolean("entity", rule.entity.has_value());
  w.key("probe");
  if (rule.entity && rule.entity->probe != rules::Probe::none) {
    w.string(rules::probe_name(rule.entity->probe));
  } else {
    w.null();
  }
}

void write_rule(JsonWriter& w, const rules::CompiledRule& rule) {
  w.begin_object();
  w.string("id", rule.id);
  w.string("group", rule.group->id);
  w.string("group_title", rule.group->title);
  w.boolean("draft", rule.group->draft);
  write_rule_title(w, *rule.source);
  w.string("label", rules::label_name(rule.source->label));
  write_entity_fields(w, *rule.source);
  w.string("explain", rule.source->explain);
  w.string("source", rule.user ? "user" : "builtin");
  w.string("file", rule.group->file);
  w.end_object();
}

void write_ref(JsonWriter& w, const rules::Index& index, const rules::Match& match) {
  const rules::CompiledRule& rule = index.rules().rule(match.rule);
  w.begin_object();
  w.integer("id", match.node);
  w.string("rule", rule.id);
  write_rule_title(w, *rule.source);
  w.end_object();
}

// A place at or above a node: the entity that the page names.
void write_place(JsonWriter& w, const rules::Index& index, const rules::Entities* entities,
                 const tree::Tree& tree, const rules::Match& match) {
  const NodeRef node(match.node);
  w.begin_object();
  w.integer("id", match.node);
  write_place_rule_fields(w, index.rules().rule(match.rule));
  w.integer("allocated", tree.allocated(node));
  w.integer("files", tree.files(node));
  if (const rules::NamedPlace* named = entities != nullptr ? entities->find(node) : nullptr) {
    w.key("entity");
    write_entity(w, *entities, *named, true);
  }
  w.end_object();
}

bool usable(const RulesState* state, const ReadyScan& scan) {
  return state != nullptr && state->matched(scan.id);
}

void write_folder(JsonWriter& w, const ReadyScan* scan, NodeRef folder) {
  w.key("folder");
  if (scan == nullptr) {
    w.null();
    return;
  }
  w.begin_object();
  w.integer("id", folder.value());
  w.string("path", scan->tree->path(folder));
  w.end_object();
}

}  // namespace

void write_rule_title(JsonWriter& w, const rules::Rule& rule) {
  w.string("title", rule.title);
  if (rule.untitled) {
    w.boolean("untitled", true);
  }
}

void write_entity(JsonWriter& w, const rules::Entities& entities, const rules::NamedPlace& place,
                  bool probe) {
  const rules::Thing& thing = entities.thing(place);
  w.begin_object();
  w.string("name", place.name);
  w.string("key", thing.key);
  w.integer("total", thing.total);
  w.integer("places", thing.places);
  if (!thing.family.empty()) {
    w.string("family", thing.family);
    w.string("unit", thing.unit);
  }
  if (probe) {
    w.key("probe");
    if (place.fact.state == rules::ProbeState::none) {
      w.null();
    } else {
      w.begin_object();
      w.string("kind", rules::probe_name(place.fact.kind));
      w.string("state", rules::probe_state_name(place.fact.state));
      w.string("text", place.fact.text);
      w.key("exists");
      if (place.fact.exists) {
        w.boolean(*place.fact.exists);
      } else {
        w.null();
      }
      w.end_object();
    }
  }
  w.end_object();
}

void write_place_rule_fields(JsonWriter& w, const rules::CompiledRule& rule) {
  w.string("rule", rule.id);
  write_rule_title(w, *rule.source);
  w.string("label", rules::label_name(rule.source->label));
}

std::string rules_body(const RulesState& state, const ReadyScan* scan, NodeRef folder) {
  const rules::Index* index = state.index.get();
  const bool current = scan != nullptr && usable(&state, *scan);
  const bool of_tree = scan != nullptr && index != nullptr && state.index_scan == scan->id;
  const std::optional<rules::Subtree> inside =
      of_tree ? std::optional<rules::Subtree>(std::in_place, *scan->tree, folder) : std::nullopt;
  // Per rule: the matches in the folder when the result is of this tree; else, for the whole
  // scan only, the counts of the last result.
  std::vector<rules::RuleCount> counts;
  if (inside) {
    counts = rules::counts_in(*index, *scan->tree, *inside);
  } else if (index != nullptr && folder == tree::kRoot) {
    counts.assign(index->counts().begin(), index->counts().end());
  }
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("revision", state.revision);
  w.string("state", state.phase == RulesPhase::matching ? "matching" : "ready");
  w.key("scan_id");
  if (index != nullptr) {
    w.integer(state.index_scan);
  } else {
    w.null();
  }
  w.boolean("current", current);
  write_folder(w, scan, folder);
  w.integer("match_ms", state.match_ms);
  w.begin_array("groups");
  for (const rules::Group& group : state.rules->catalog().groups) {
    w.begin_object();
    w.string("id", group.id);
    w.string("title", group.title);
    w.string("description", group.description);
    w.boolean("draft", group.draft);
    w.boolean("builtin", group.builtin);
    w.string("source", group.builtin ? "builtin" : "user");
    w.boolean("replaces_builtin", group.replaces_builtin);
    w.string("file", group.file);
    std::uint64_t places = 0;
    w.begin_array("rules");
    for (const rules::Rule& rule : group.rules) {
      const std::string id = rules::full_id(group.id, rule.id);
      const auto counted =
          index != nullptr && !counts.empty() ? index->rules().find(id) : std::nullopt;
      const rules::RuleCount count = counted ? counts[*counted] : rules::RuleCount{};
      w.begin_object();
      w.string("id", id);
      write_rule_title(w, rule);
      w.string("label", rules::label_name(rule.label));
      write_entity_fields(w, rule);
      w.boolean("off", std::ranges::contains(state.settings.off, id));
      places += count.places;
      w.integer("places", count.places);
      w.integer("allocated", count.allocated);
      w.string("explain", rule.explain);
      w.end_object();
    }
    w.end_array();
    w.integer("places", places);
    w.end_object();
  }
  w.end_array();
  w.begin_array("errors");
  for (const rules::LoadError& error : state.errors) write_error(w, error);
  w.end_array();
  w.key("settings_error");
  if (state.settings_error) {
    write_error(w, *state.settings_error);
  } else {
    w.null();
  }
  w.end_object();
  return w.text();
}

std::string places_body(const RulesState& state, const ReadyScan& scan, const PlacesQuery& query) {
  const rules::Index& index = *state.index;
  const tree::Tree& tree = *scan.tree;
  const rules::Subtree inside(tree, query.folder);
  std::vector<const rules::Match*> page;
  std::uint64_t total = 0;
  for (const rules::Match& place : index.places()) {
    if (!inside.contains(NodeRef(place.node))) continue;
    if (!query.group.empty() && index.rules().rule(place.rule).group->id != query.group) continue;
    if (total >= query.offset && page.size() < query.limit) page.push_back(&place);
    ++total;
  }

  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("scan_id", scan.id);
  w.integer("revision", state.revision);
  write_folder(w, &scan, query.folder);
  w.integer("total", total);
  w.integer("offset", query.offset);
  w.begin_array("items");
  for (const rules::Match* item : page) {
    const rules::Match& place = *item;
    const NodeRef node(place.node);
    const rules::CompiledRule& rule = index.rules().rule(place.rule);
    const std::string path = tree.path(node);
    w.begin_object();
    w.integer("id", place.node);
    w.string("path", path);
    w.string("name", node == tree::kRoot ? path : std::string(tree.name(node)));
    w.boolean("dir", tree.is_dir(node));
    w.integer("allocated", tree.allocated(node));
    w.integer("files", tree.files(node));
    w.key("rule");
    write_rule(w, rule);
    if (const auto* named = state.entities ? state.entities->find(node) : nullptr) {
      w.key("entity");
      write_entity(w, *state.entities, *named, true);
    }
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

void write_node_rules(JsonWriter& w, const RulesState* state, const ReadyScan& scan, NodeRef node) {
  w.key("rules_state");
  if (state == nullptr) {
    w.string("none");
  } else if (!usable(state, scan)) {
    w.string("matching");
  } else {
    w.string("ready");
  }
  const bool ready = usable(state, scan);
  const rules::Index* index = ready ? state->index.get() : nullptr;
  const rules::Match* own = index != nullptr ? index->find(node) : nullptr;
  const rules::Match* inside = nullptr;
  std::vector<const rules::Match*> places;
  if (index != nullptr) {
    const std::vector<NodeRef> chain = scan.tree->ancestors(node);
    for (const NodeRef above : chain) {
      const rules::Match* match = index->find(above);
      if (match == nullptr) continue;
      places.push_back(match);
      inside = match;
    }
    if (own != nullptr) places.push_back(own);
  }
  w.key("rule");
  if (own != nullptr) {
    write_rule(w, index->rules().rule(own->rule));
  } else {
    w.null();
  }
  w.key("inside");
  if (inside != nullptr) {
    write_ref(w, *index, *inside);
  } else {
    w.null();
  }
  w.begin_array("places");
  for (const rules::Match* place : places) {
    write_place(w, *index, state->entities.get(), *scan.tree, *place);
  }
  w.end_array();
}

Response rules_refused(const RulesRefusal& refusal) {
  switch (refusal.error) {
    case RulesError::not_found:
      return error(404, "not_found", refusal.message);
    case RulesError::write_failed:
      return error(500, "write_failed", refusal.message);
  }
  return error(500, "write_failed", refusal.message);
}

}  // namespace maior::api
