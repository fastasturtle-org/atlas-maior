#include "api/tree_body.h"

#include <cmath>

#include "api/json_body.h"
#include "api/rules_body.h"
#include "query/groups.h"

namespace maior::api {
namespace {

using tree::NodeRef;
using tree::Tree;

std::uint64_t kind_number(tree::NodeKind kind) { return kind == tree::NodeKind::dir ? 1 : 0; }

// Only on a folder of another file system that the scan did not enter.
void write_not_entered(JsonWriter& w, const ReadyScan& scan, NodeRef node) {
  if (!scan.is_not_entered(node)) return;
  w.key("not_entered");
  w.boolean(true);
}

void write_stamp(JsonWriter& w, const RulesStamp& stamp) {
  w.key("state");
  w.string(stamp.ready ? "ready" : "matching");
  w.key("revision");
  w.integer(stamp.revision);
}

void write_totals(JsonWriter& w, std::string_view key, std::int64_t id,
                  const query::GroupTotals& totals) {
  w.begin_object();
  w.key(key);
  w.signed_integer(id);
  w.key("allocated");
  w.integer(totals.allocated);
  w.key("logical");
  w.integer(totals.logical);
  w.key("files");
  w.integer(totals.files);
  w.end_object();
}

}  // namespace

namespace {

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

std::string node_body(const ReadyScan& scan, const query::NodeInfo& info, const Backend& backend) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("scan_id");
  w.integer(scan.id);
  w.key("id");
  w.integer(info.node.value());
  w.key("name");
  w.string(info.name);
  w.key("path");
  w.string(info.path);
  w.key("kind");
  w.integer(kind_number(info.kind));
  w.key("allocated");
  w.integer(info.allocated);
  w.key("logical");
  w.integer(info.logical);
  w.key("files");
  w.integer(info.files);
  w.key("dirs");
  w.integer(info.dirs);
  write_time(w, "created", info.created);
  write_time(w, "modified", info.modified);
  write_not_entered(w, scan, info.node);
  const auto reason = refusal(scan, info.node, info.path, backend);
  w.key("deletable");
  w.boolean(backend.delete_enabled() && !reason);
  w.key("protected");
  if (reason) {
    w.string(*reason);
    if (backend.review_enabled() && backend.can_review_owner(scan, info.node)) {
      w.key("can_review_owner");
      w.boolean(true);
    }
  } else {
    w.null();
  }
  w.key("ancestors");
  w.begin_array();
  for (const query::Ancestor& ancestor : info.ancestors) {
    w.begin_object();
    w.key("id");
    w.integer(ancestor.node.value());
    w.key("name");
    w.string(ancestor.name);
    w.end_object();
  }
  w.end_array();
  const auto rules = backend.rules_state();
  write_node_rules(w, rules.get(), scan, info.node);
  w.end_object();
  return w.text();
}

std::string children_body(const ReadyScan& scan, NodeRef node, const query::ChildrenPage& page,
                          const Backend& backend) {
  const Tree& tree = *scan.tree;
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("scan_id");
  w.integer(scan.id);
  w.key("id");
  w.integer(node.value());
  w.key("total");
  w.integer(page.total);
  w.key("offset");
  w.integer(page.offset);
  w.key("items");
  w.begin_array();
  for (const NodeRef child : page.items) {
    w.begin_object();
    w.key("id");
    w.integer(child.value());
    w.key("name");
    w.string(tree.name(child));
    w.key("kind");
    w.integer(kind_number(tree.kind(child)));
    w.key("allocated");
    w.integer(tree.allocated(child));
    w.key("logical");
    w.integer(tree.logical(child));
    w.key("files");
    w.integer(tree.files(child));
    write_time(w, "created", tree.created(child));
    write_time(w, "modified", tree.modified(child));
    w.key("group");
    w.signed_integer(query::file_type_key(tree, child));
    write_not_entered(w, scan, child);
    // As in node: the path check is in memory, no access to the disk.
    const auto reason = refusal(scan, child, tree.path(child), backend);
    w.key("deletable");
    w.boolean(backend.delete_enabled() && !reason);
    if (reason) {
      w.key("protected");
      w.string(*reason);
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
  w.key("scan_id");
  w.integer(scan.id);
  w.key("id");
  w.integer(node.value());
  w.key("w");
  w.tenths(map.width);
  w.key("h");
  w.tenths(map.height);
  w.key("truncated");
  w.boolean(result.truncated);
  w.key("rects");
  w.begin_array();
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
  w.key("labels");
  w.begin_object();
  for (const NodeRef label : result.labels) {
    w.key(std::to_string(label.value()));
    w.string(tree.name(label));
  }
  w.end_object();
  w.key("values");
  w.begin_object();
  for (const NodeRef label : result.labels) {
    w.key(std::to_string(label.value()));
    w.integer(map.set != nullptr ? map.set->value(label)
                                 : query::metric_value(tree, label, map.metric));
  }
  w.end_object();
  w.key("chains");
  w.begin_object();
  for (const query::Chain& chain : result.chains) {
    w.key(std::to_string(chain.top.value()));
    w.begin_array();
    for (const NodeRef member : chain.members) w.integer(member.value());
    w.end_array();
  }
  w.end_object();
  if (rules.stamp) {
    w.key("rules");
    w.begin_object();
    write_stamp(w, *rules.stamp);
    w.end_object();
  }
  if (rules.places) {
    w.key("places");
    w.begin_object();
    for (const auto& [place, slot] : rules.places->nodes) {
      w.key(std::to_string(place.value()));
      w.integer(slot);
    }
    w.end_object();
    w.key("place_rules");
    w.begin_array();
    for (const rules::CompiledRule* rule : rules.places->rules) {
      w.begin_object();
      write_place_rule_fields(w, *rule);
      w.end_object();
    }
    w.end_array();
    if (rules.entities) {
      w.key("entities");
      w.begin_object();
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
    w.key("set");
    w.begin_object();
    w.key("revision");
    w.integer(set->revision);
    w.key("hidden");
    w.integer(set->hidden);
    w.key("hidden_allocated");
    w.integer(set->hidden_allocated);
    w.end_object();
  }
  w.end_object();
  return w.text();
}

std::string breakdown_body(const ReadyScan& scan, NodeRef node, const query::Breakdown& sums,
                           const query::AgeBreakdown& ages) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("scan_id");
  w.integer(scan.id);
  w.key("id");
  w.integer(node.value());
  w.key("groups");
  w.begin_array();
  for (std::size_t group = 0; group < sums.size(); ++group) {
    write_totals(w, "group", static_cast<std::int64_t>(group), sums[group]);
  }
  w.end_array();
  w.key("ages");
  w.begin_array();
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
  w.key("groups");
  w.begin_array();
  for (const query::Group& group : query::groups()) {
    w.begin_object();
    w.key("id");
    w.integer(static_cast<std::uint64_t>(group.id));
    w.key("name");
    w.string(group.name);
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

}  // namespace maior::api
