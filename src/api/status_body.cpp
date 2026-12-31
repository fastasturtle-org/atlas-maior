#include "api/status_body.h"

#include <cmath>
#include <ranges>

#include "api/delete_body.h"
#include "api/json_body.h"

namespace maior::api {
namespace {

std::string_view state_name(ScanState state) {
  switch (state) {
    case ScanState::scanning:
      return "scanning";
    case ScanState::ready:
      return "ready";
    case ScanState::failed:
      return "failed";
    case ScanState::cancelled:
      return "cancelled";
  }
  return "failed";
}

// The status is asked for every few seconds: the list stops here, the count does not.
constexpr std::size_t kNotEnteredShown = 100;

void write_stats(JsonWriter& w, const ReadyScan& scan) {
  const ScanStats& stats = scan.stats;
  w.begin_object();
  w.integer("files", stats.files);
  w.integer("dirs", stats.dirs);
  w.integer("allocated", stats.allocated);
  w.integer("logical", stats.logical);
  w.integer("errors", stats.errors);
  if (stats.errors && stats.denied) {
    w.integer("access_denied", *stats.denied);
  }
  if (stats.shared_clones) {
    w.boolean("shared_clones", true);
  }
  w.integer("elapsed_ms", stats.elapsed_ms);
  w.integer("finished_unix_ms", stats.finished_unix_ms);
  if (stats.mft || !stats.fallback.empty()) {
    w.string("reader", stats.mft ? "mft" : "walk");
    w.key("fallback");
    if (stats.fallback.empty())
      w.null();
    else
      w.string(stats.fallback);
  }
  w.begin_object("not_entered");
  w.integer("count", scan.not_entered.size());
  w.begin_array("items");
  for (const tree::NodeRef node : scan.not_entered | std::views::take(kNotEnteredShown)) {
    w.begin_object();
    w.integer("id", node.value());
    w.string("path", scan.tree->path(node));
    w.end_object();
  }
  w.end_array();
  w.end_object();
  if (!scan.read_errors.empty()) {
    w.begin_array("read_errors");
    for (const ReadError& issue : scan.read_errors) {
      w.begin_object();
      w.string("path", issue.path);
      w.string("kind", issue.listing ? "read_dir" : "entry");
      w.boolean("denied", issue.denied);
      w.end_object();
    }
    w.end_array();
  }
  w.end_object();
}

void write_progress(JsonWriter& w, const Progress& progress) {
  w.begin_object();
  w.integer("files", progress.files);
  w.integer("dirs", progress.dirs);
  w.integer("allocated", progress.allocated);
  w.integer("elapsed_ms", progress.elapsed_ms);
  w.key("expected");
  if (progress.expected) {
    w.begin_object();
    w.integer("items", progress.expected->items);
    w.string("source",
             progress.expected->source == ExpectedSource::volume ? "volume" : "last_scan");
    w.end_object();
  } else {
    w.null();
  }
  w.key("map");
  if (progress.map) {
    w.begin_object();
    w.integer("revision", progress.map->revision);
    w.boolean("final", progress.map->final);
    w.end_object();
  } else {
    w.null();
  }
  w.end_object();
}

// As in the treemap: the edges round, not the sizes.
void write_box(JsonWriter& w, const treemap::Rect& box) {
  const auto tenths = [](double value) { return std::round(value * 10.0) / 10.0; };
  const double x = tenths(box.x);
  const double y = tenths(box.y);
  w.tenths(x);
  w.tenths(y);
  w.tenths(tenths(box.x + box.w) - x);
  w.tenths(tenths(box.y + box.h) - y);
}

}  // namespace

std::string status_body(const Status& status, std::string_view build, bool ssh_sources,
                        bool ssh_bundle_missing, std::string_view instance) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.string("state", state_name(status.state));
  w.string("root_path", status.root_path);
  if (!status.system.empty()) {
    w.string("system", status.system);
  }
  w.key("scan_id");
  if (status.ready) {
    w.integer(status.ready->id);
  } else {
    w.null();
  }
  w.key("scanning");
  if (status.scanning) {
    write_progress(w, *status.scanning);
  } else {
    w.null();
  }
  w.key("ready");
  if (status.ready) {
    write_stats(w, *status.ready);
  } else {
    w.null();
  }
  w.key("error");
  if (status.error) {
    w.string(*status.error);
  } else {
    w.null();
  }
  w.boolean("cancelled", status.cancelled);
  w.key("volume");
  if (status.volume) {
    w.begin_object();
    w.integer("total", status.volume->total);
    w.integer("free", status.volume->free);
    w.end_object();
  } else {
    w.null();
  }
  w.string("build", build);
  w.string("map_instance", instance);
  w.boolean("reveal_enabled", status.reveal_enabled);
  w.boolean("delete_enabled", status.delete_enabled);
  w.boolean("review_enabled", status.review_enabled || status.delete_enabled);
  w.string("delete_state", delete_state_name(status.delete_state));
  w.key("set");
  if (status.set) {
    w.begin_object();
    w.integer("revision", status.set->revision);
    w.integer("places", status.set->places);
    w.end_object();
  } else {
    w.null();
  }
  w.string("set_delete_state", delete_state_name(status.set_delete_state));
  w.key("rules");
  if (status.rules) {
    w.begin_object();
    w.integer("revision", status.rules->revision);
    w.string("state", status.rules->phase == RulesPhase::matching ? "matching" : "ready");
    w.integer("errors", status.rules->errors);
    w.end_object();
  } else {
    w.null();
  }
  w.key("shape");
  if (status.shape) {
    w.begin_object();
    w.integer("finished_unix_ms", status.shape->finished_unix_ms);
    w.boolean("named", status.shape->named);
    w.end_object();
  } else {
    w.null();
  }
  w.boolean("last_scan_saved", status.last_scan_saved);
  w.boolean("ssh_sources", ssh_sources);
  if (ssh_bundle_missing) {
    w.boolean("ssh_bundle_missing", true);
  }
  w.end_object();
  return w.text();
}

std::string shape_body(const ShapeMap& map, double width, double height) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("finished_unix_ms", map.finished_unix_ms);
  w.tenths("w", width);
  w.tenths("h", height);
  w.begin_array("rects");
  for (const store::ShapeRect& rect : map.rects) {
    w.begin_array();
    w.integer(rect.block);
    if (rect.parent == store::kNoParent) {
      w.signed_integer(-1);
    } else {
      w.integer(rect.parent);
    }
    w.integer(rect.depth);
    w.integer(rect.dir ? 1 : 0);
    w.signed_integer(-1);
    write_box(w, rect.box);
    w.signed_integer(-1);
    w.end_array();
  }
  w.end_array();
  w.begin_object("labels");
  for (const auto& [block, name] : map.labels) {
    w.string(std::to_string(block), name);
  }
  w.end_object();
  w.end_object();
  return w.text();
}

namespace {

void write_cell(JsonWriter& w, const LiveItem& item) {
  w.begin_object();
  w.signed_integer("id", item.id);
  w.signed_integer("parent", item.parent);
  w.integer("kind", item.kind);
  w.integer("size", item.size);
  w.integer("counted", item.counted);
  w.integer("state", item.state);
  w.integer("count", item.count);
  w.signed_integer("group", item.group);
  if (!item.name.empty()) {
    w.string("name", item.name);
  }
  w.end_object();
}

}  // namespace

std::string scan_map_body(const ScanMap& map) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("revision", map.revision);
  w.boolean("final", map.final);
  w.boolean("before", map.before);
  w.key("total");
  if (map.total) {
    w.integer(*map.total);
  } else {
    w.null();
  }
  w.begin_array("cells");
  for (const LiveItem& item : map.cells) write_cell(w, item);
  w.end_array();
  w.end_object();
  return w.text();
}

std::string scan_folder_body(const FolderMap& map) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.signed_integer("id", map.id);
  w.tenths("w", map.width);
  w.tenths("h", map.height);
  w.begin_array("rects");
  for (const FolderRect& rect : map.rects) {
    w.begin_array();
    w.signed_integer(rect.id);
    w.signed_integer(rect.parent);
    w.integer(rect.depth);
    w.integer(rect.kind);
    w.signed_integer(rect.group);
    write_box(w, rect.box);
    w.signed_integer(-1);
    w.end_array();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

}  // namespace maior::api
