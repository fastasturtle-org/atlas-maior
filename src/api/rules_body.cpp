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
  w.key("file");
  w.string(error.file);
  w.key("line");
  w.integer(error.line);
  w.key("column");
  w.integer(error.column);
  w.key("key");
  w.string(error.key);
  w.key("message");
  w.string(error.message);
  w.end_object();
}

// "entity" and "probe" of a rule object.
void write_entity_fields(JsonWriter& w, const rules::Rule& rule) {
  w.key("entity");
  w.boolean(rule.entity.has_value());
  w.key("probe");
  if (rule.entity && rule.entity->probe != rules::Probe::none) {
    w.string(rules::probe_name(rule.entity->probe));
  } else {
    w.null();
  }
}

void write_rule(JsonWriter& w, const rules::CompiledRule& rule) {
  w.begin_object();
  w.key("id");
  w.string(rule.id);
  w.key("group");
  w.string(rule.group->id);
  w.key("group_title");
  w.string(rule.group->title);
  w.key("draft");
  w.boolean(rule.group->draft);
  write_rule_title(w, *rule.source);
  w.key("label");
  w.string(rules::label_name(rule.source->label));
  write_entity_fields(w, *rule.source);
  w.key("explain");
  w.string(rule.source->explain);
  w.key("source");
  w.string(rule.user ? "user" : "builtin");
  w.key("file");
  w.string(rule.group->file);
  w.end_object();
}

void write_ref(JsonWriter& w, const rules::Index& index, const rules::Match& match) {
  const rules::CompiledRule& rule = index.rules().rule(match.rule);
  w.begin_object();
  w.key("id");
  w.integer(match.node);
  w.key("rule");
  w.string(rule.id);
  write_rule_title(w, *rule.source);
  w.end_object();
}

// A place at or above a node: the entity that the page names.
void write_place(JsonWriter& w, const rules::Index& index, const rules::Entities* entities,
                 const tree::Tree& tree, const rules::Match& match) {
  const NodeRef node(match.node);
  w.begin_object();
  w.key("id");
  w.integer(match.node);
  write_place_rule_fields(w, index.rules().rule(match.rule));
  w.key("allocated");
  w.integer(tree.allocated(node));
  w.key("files");
  w.integer(tree.files(node));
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
  w.key("id");
  w.integer(folder.value());
  w.key("path");
  w.string(scan->tree->path(folder));
  w.end_object();
}

}  // namespace

void write_rule_title(JsonWriter& w, const rules::Rule& rule) {
  w.key("title");
  w.string(rule.title);
  if (rule.untitled) {
    w.key("untitled");
    w.boolean(true);
  }
}

void write_entity(JsonWriter& w, const rules::Entities& entities, const rules::NamedPlace& place,
                  bool probe) {
  const rules::Thing& thing = entities.thing(place);
  w.begin_object();
  w.key("name");
  w.string(place.name);
  w.key("key");
  w.string(thing.key);
  w.key("total");
  w.integer(thing.total);
  w.key("places");
  w.integer(thing.places);
  if (!thing.family.empty()) {
    w.key("family");
    w.string(thing.family);
    w.key("unit");
    w.string(thing.unit);
  }
  if (probe) {
    w.key("probe");
    if (place.fact.state == rules::ProbeState::none) {
      w.null();
    } else {
      w.begin_object();
      w.key("kind");
      w.string(rules::probe_name(place.fact.kind));
      w.key("state");
      w.string(rules::probe_state_name(place.fact.state));
      w.key("text");
      w.string(place.fact.text);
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
  w.key("rule");
  w.string(rule.id);
  write_rule_title(w, *rule.source);
  w.key("label");
  w.string(rules::label_name(rule.source->label));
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
  w.key("revision");
  w.integer(state.revision);
  w.key("state");
  w.string(state.phase == RulesPhase::matching ? "matching" : "ready");
  w.key("scan_id");
  if (index != nullptr) {
    w.integer(state.index_scan);
  } else {
    w.null();
  }
  w.key("current");
  w.boolean(current);
  write_folder(w, scan, folder);
  w.key("match_ms");
  w.integer(state.match_ms);
  w.key("groups");
  w.begin_array();
  for (const rules::Group& group : state.rules->catalog().groups) {
    w.begin_object();
    w.key("id");
    w.string(group.id);
    w.key("title");
    w.string(group.title);
    w.key("description");
    w.string(group.description);
    w.key("draft");
    w.boolean(group.draft);
    w.key("builtin");
    w.boolean(group.builtin);
    w.key("source");
    w.string(group.builtin ? "builtin" : "user");
    w.key("replaces_builtin");
    w.boolean(group.replaces_builtin);
    w.key("file");
    w.string(group.file);
    std::uint64_t places = 0;
    w.key("rules");
    w.begin_array();
    for (const rules::Rule& rule : group.rules) {
      const std::string id = rules::full_id(group.id, rule.id);
      const auto counted =
          index != nullptr && !counts.empty() ? index->rules().find(id) : std::nullopt;
      const rules::RuleCount count = counted ? counts[*counted] : rules::RuleCount{};
      w.begin_object();
      w.key("id");
      w.string(id);
      write_rule_title(w, rule);
      w.key("label");
      w.string(rules::label_name(rule.label));
      write_entity_fields(w, rule);
      w.key("off");
      w.boolean(std::ranges::contains(state.settings.off, id));
      places += count.places;
      w.key("places");
      w.integer(count.places);
      w.key("allocated");
      w.integer(count.allocated);
      w.key("explain");
      w.string(rule.explain);
      w.end_object();
    }
    w.end_array();
    w.key("places");
    w.integer(places);
    w.end_object();
  }
  w.end_array();
  w.key("errors");
  w.begin_array();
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
  w.key("scan_id");
  w.integer(scan.id);
  w.key("revision");
  w.integer(state.revision);
  write_folder(w, &scan, query.folder);
  w.key("total");
  w.integer(total);
  w.key("offset");
  w.integer(query.offset);
  w.key("items");
  w.begin_array();
  for (const rules::Match* item : page) {
    const rules::Match& place = *item;
    const NodeRef node(place.node);
    const rules::CompiledRule& rule = index.rules().rule(place.rule);
    const std::string path = tree.path(node);
    w.begin_object();
    w.key("id");
    w.integer(place.node);
    w.key("path");
    w.string(path);
    w.key("name");
    w.string(node == tree::kRoot ? path : std::string(tree.name(node)));
    w.key("dir");
    w.boolean(tree.is_dir(node));
    w.key("allocated");
    w.integer(tree.allocated(node));
    w.key("files");
    w.integer(tree.files(node));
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
  w.key("places");
  w.begin_array();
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
