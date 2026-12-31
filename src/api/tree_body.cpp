#include "api/tree_body.h"

#include <cmath>

#include "api/json_body.h"
#include "api/rules_body.h"
#include "query/groups.h"

namespace maior::api {
namespace {

using tree::NodeRef;
using tree::Tree;

void write_id_and_name(JsonWriter& w, const Tree& tree, NodeRef node) {
  w.integer("id", node.value());
  w.string("name", tree.name(node));
}

void write_kind_and_size(JsonWriter& w, const Tree& tree, NodeRef node) {
  w.integer("kind", tree.is_dir(node) ? 1 : 0);
  w.integer("allocated", tree.allocated(node));
  w.integer("logical", tree.logical(node));
  w.integer("files", tree.files(node));
}

// Only on a folder of another file system that the scan did not enter.
void write_not_entered(JsonWriter& w, const ReadyScan& scan, NodeRef node) {
  if (!scan.is_not_entered(node)) return;
  w.boolean("not_entered", true);
}

void write_stamp(JsonWriter& w, const RulesStamp& stamp) {
  w.string("state", stamp.ready ? "ready" : "matching");
  w.integer("revision", stamp.revision);
}

void write_totals(JsonWriter& w, std::string_view key, std::int64_t id,
                  const query::GroupTotals& totals) {
  w.begin_object();
  w.signed_integer(key, id);
  w.integer("allocated", totals.allocated);
  w.integer("logical", totals.logical);
  w.integer("files", totals.files);
  w.end_object();
}

// The UI can decline actions on known mounts without touching the disk. Actual
// removal checks the live path again because mounts can change after the scan.
std::optional<std::string> refusal(const ReadyScan& scan, NodeRef node, std::string_view path,
                                   const Backend& backend) {
  auto reason = backend.protection(path);
  if (!reason && scan.is_not_entered(node)) reason = "a mount point of another file system";
  if (!reason) {
    for (const auto& mount : scan.crossed_mounts) {
      if (path == mount || (path.starts_with(mount) && path[mount.size()] == '/'))
        return "a mounted folder or its contents";
    }
  }
  return reason;
}

}  // namespace

std::string node_body(const ReadyScan& scan, NodeRef node, const Backend& backend) {
  const Tree& tree = *scan.tree;
  const std::string path = tree.path(node);
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("scan_id", scan.id);
  write_id_and_name(w, tree, node);
  w.string("path", path);
  write_kind_and_size(w, tree, node);
  w.integer("dirs", tree.dirs(node));
  write_time(w, "created", tree.created(node));
  write_time(w, "modified", tree.modified(node));
  write_not_entered(w, scan, node);
  const auto reason = refusal(scan, node, path, backend);
  w.boolean("deletable", backend.delete_enabled() && !reason);
  w.key("protected");
  if (reason) {
    w.string(*reason);
    if (backend.review_enabled() && backend.can_review_owner(scan, node)) {
      w.boolean("can_review_owner", true);
    }
  } else {
    w.null();
  }
  w.begin_array("ancestors");
  for (const NodeRef ancestor : tree.ancestors(node)) {
    w.begin_object();
    write_id_and_name(w, tree, ancestor);
    w.end_object();
  }
  w.end_array();
  const auto rules = backend.rules_state();
  write_node_rules(w, rules.get(), scan, node);
  w.end_object();
  return w.text();
}

std::string children_body(const ReadyScan& scan, NodeRef node, const query::ChildrenPage& page,
                          const Backend& backend) {
  const Tree& tree = *scan.tree;
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("scan_id", scan.id);
  w.integer("id", node.value());
  w.integer("total", page.total);
  w.integer("offset", page.offset);
  w.begin_array("items");
  for (const NodeRef child : page.items) {
    w.begin_object();
    write_id_and_name(w, tree, child);
    write_kind_and_size(w, tree, child);
    write_time(w, "created", tree.created(child));
    write_time(w, "modified", tree.modified(child));
    w.signed_integer("group", query::file_type_key(tree, child));
    write_not_entered(w, scan, child);
    // As in node: the path check is in memory, no access to the disk.
    const auto reason = refusal(scan, child, tree.path(child), backend);
    w.boolean("deletable", backend.delete_enabled() && !reason);
    if (reason) {
      w.string("protected", *reason);
    }
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

MapPlaces map_places(const rules::Index& index, const query::TreemapResult& result) {
  MapPlaces places;
  std::vector<std::uint32_t> slot_of(index.rules().rules().size(), UINT32_MAX);
  const auto add = [&](NodeRef node) {
    const rules::Match* match = index.find(node);
    if (match == nullptr) return;
    std::uint32_t& slot = slot_of[match->rule];
    if (slot == UINT32_MAX) {
      slot = static_cast<std::uint32_t>(places.rules.size());
      places.rules.push_back(&index.rules().rule(match->rule));
    }
    places.nodes.emplace_back(node, slot);
  };
  for (const query::MapRect& rect : result.rects) {
    if (rect.kind != query::RectKind::other) add(rect.node);
  }
  for (const query::Chain& chain : result.chains) {
    for (const NodeRef member : chain.members) add(member);
  }
  return places;
}

std::string treemap_body(const ReadyScan& scan, NodeRef node, const query::TreemapRequest& map,
                         const query::TreemapResult& result, const MapRules& rules,
                         const std::optional<MapSet>& set) {
  const Tree& tree = *scan.tree;
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("scan_id", scan.id);
  w.integer("id", node.value());
  w.tenths("w", map.width);
  w.tenths("h", map.height);
  w.boolean("truncated", result.truncated);
  w.begin_array("rects");
  for (const query::MapRect& rect : result.rects) {
    w.begin_array();
    write_wire_id(w, rect.node);
    write_wire_id(w, rect.parent);
    w.integer(rect.depth);
    w.integer(static_cast<std::uint64_t>(rect.kind));
    w.signed_integer(rect.color);
    // The edges round, not the sizes, so an edge that two rects share stays one edge.
    const auto tenths = [](double value) { return std::round(value * 10.0) / 10.0; };
    const double x = tenths(rect.box.x);
    const double y = tenths(rect.box.y);
    w.tenths(x);
    w.tenths(y);
    w.tenths(tenths(rect.box.x + rect.box.w) - x);
    w.tenths(tenths(rect.box.y + rect.box.h) - y);
    w.signed_integer(rect.age);
    w.end_array();
  }
  w.end_array();
  w.begin_object("labels");
  for (const NodeRef label : result.labels) {
    w.string(std::to_string(label.value()), tree.name(label));
  }
  w.end_object();
  w.begin_object("values");
  for (const NodeRef label : result.labels) {
    w.key(std::to_string(label.value()));
    w.integer(map.set != nullptr ? map.set->value(label)
                                 : query::metric_value(tree, label, map.metric));
  }
  w.end_object();
  w.begin_object("chains");
  for (const query::Chain& chain : result.chains) {
    w.begin_array(std::to_string(chain.top.value()));
    for (const NodeRef member : chain.members) w.integer(member.value());
    w.end_array();
  }
  w.end_object();
  if (rules.stamp) {
    w.begin_object("rules");
    write_stamp(w, *rules.stamp);
    w.end_object();
  }
  if (rules.places) {
    w.begin_object("places");
    for (const auto& [place, slot] : rules.places->nodes) {
      w.integer(std::to_string(place.value()), slot);
    }
    w.end_object();
    w.begin_array("place_rules");
    for (const rules::CompiledRule* rule : rules.places->rules) {
      w.begin_object();
      write_place_rule_fields(w, *rule);
      w.end_object();
    }
    w.end_array();
    if (rules.entities) {
      w.begin_object("entities");
      for (const auto& [place, slot] : rules.places->nodes) {
        const rules::NamedPlace* named = rules.named ? rules.named->find(place) : nullptr;
        if (named == nullptr) continue;
        w.key(std::to_string(place.value()));
        write_entity(w, *rules.named, *named, false);
      }
      w.end_object();
    }
  }
  if (set) {
    w.begin_object("set");
    w.integer("revision", set->revision);
    w.integer("hidden", set->hidden);
    w.integer("hidden_allocated", set->hidden_allocated);
    w.end_object();
  }
  w.end_object();
  return w.text();
}

std::string breakdown_body(const ReadyScan& scan, NodeRef node, const query::Breakdown& sums,
                           const query::AgeBreakdown& ages) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("scan_id", scan.id);
  w.integer("id", node.value());
  w.begin_array("groups");
  for (std::size_t group = 0; group < sums.size(); ++group) {
    write_totals(w, "group", static_cast<std::int64_t>(group), sums[group]);
  }
  w.end_array();
  w.begin_array("ages");
  for (std::size_t slot = 0; slot < ages.size(); ++slot) {
    const auto age =
        slot < query::kAgeClassCount ? static_cast<std::int64_t>(slot) : query::kUnknownAge;
    write_totals(w, "age", age, ages[slot]);
  }
  w.end_array();
  w.end_object();
  return w.text();
}

std::string groups_body() {
  JsonWriter w(kCompact);
  w.begin_object();
  w.begin_array("groups");
  for (const query::Group& group : query::groups()) {
    w.begin_object();
    w.integer("id", static_cast<std::uint64_t>(group.id));
    w.string("name", group.name);
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

}  // namespace maior::api
