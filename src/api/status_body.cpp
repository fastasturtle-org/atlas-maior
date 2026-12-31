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
  w.key("files");
  w.integer(stats.files);
  w.key("dirs");
  w.integer(stats.dirs);
  w.key("allocated");
  w.integer(stats.allocated);
  w.key("logical");
  w.integer(stats.logical);
  w.key("errors");
  w.integer(stats.errors);
  if (stats.errors && stats.denied) {
    w.key("access_denied");
    w.integer(*stats.denied);
  }
  if (stats.shared_clones) {
    w.key("shared_clones");
    w.boolean(true);
  }
  w.key("elapsed_ms");
  w.integer(stats.elapsed_ms);
  w.key("finished_unix_ms");
  w.integer(stats.finished_unix_ms);
  if (stats.mft || !stats.fallback.empty()) {
    w.key("reader");
    w.string(stats.mft ? "mft" : "walk");
    w.key("fallback");
    if (stats.fallback.empty())
      w.null();
    else
      w.string(stats.fallback);
  }
  w.key("not_entered");
  w.begin_object();
  w.key("count");
  w.integer(scan.not_entered.size());
  w.key("items");
  w.begin_array();
  for (const tree::NodeRef node : scan.not_entered | std::views::take(kNotEnteredShown)) {
    w.begin_object();
    w.key("id");
    w.integer(node.value());
    w.key("path");
    w.string(scan.tree->path(node));
    w.end_object();
  }
  w.end_array();
  w.end_object();
  if (!scan.read_errors.empty()) {
    w.key("read_errors");
    w.begin_array();
    for (const ReadError& issue : scan.read_errors) {
      w.begin_object();
      w.key("path");
      w.string(issue.path);
      w.key("kind");
      w.string(issue.listing ? "read_dir" : "entry");
      w.key("denied");
      w.boolean(issue.denied);
      w.end_object();
    }
    w.end_array();
  }
  w.end_object();
}

void write_progress(JsonWriter& w, const Progress& progress) {
  w.begin_object();
  w.key("files");
  w.integer(progress.files);
  w.key("dirs");
  w.integer(progress.dirs);
  w.key("allocated");
  w.integer(progress.allocated);
  w.key("elapsed_ms");
  w.integer(progress.elapsed_ms);
  w.key("expected");
  if (progress.expected) {
    w.begin_object();
    w.key("items");
    w.integer(progress.expected->items);
    w.key("source");
    w.string(progress.expected->source == ExpectedSource::volume ? "volume" : "last_scan");
    w.end_object();
  } else {
    w.null();
  }
  w.key("map");
  if (progress.map) {
    w.begin_object();
    w.key("revision");
    w.integer(progress.map->revision);
    w.key("final");
    w.boolean(progress.map->final);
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
  w.key("state");
  w.string(state_name(status.state));
  w.key("root_path");
  w.string(status.root_path);
  if (!status.system.empty()) {
    w.key("system");
    w.string(status.system);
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
  w.key("cancelled");
  w.boolean(status.cancelled);
  w.key("volume");
  if (status.volume) {
    w.begin_object();
    w.key("total");
    w.integer(status.volume->total);
    w.key("free");
    w.integer(status.volume->free);
    w.end_object();
  } else {
    w.null();
  }
  w.key("build");
  w.string(build);
  w.key("map_instance");
  w.string(instance);
  w.key("reveal_enabled");
  w.boolean(status.reveal_enabled);
  w.key("delete_enabled");
  w.boolean(status.delete_enabled);
  w.key("review_enabled");
  w.boolean(status.review_enabled || status.delete_enabled);
  w.key("delete_state");
  w.string(delete_state_name(status.delete_state));
  w.key("set");
  if (status.set) {
    w.begin_object();
    w.key("revision");
    w.integer(status.set->revision);
    w.key("places");
    w.integer(status.set->places);
    w.end_object();
  } else {
    w.null();
  }
  w.key("set_delete_state");
  w.string(delete_state_name(status.set_delete_state));
  w.key("rules");
  if (status.rules) {
    w.begin_object();
    w.key("revision");
    w.integer(status.rules->revision);
    w.key("state");
    w.string(status.rules->phase == RulesPhase::matching ? "matching" : "ready");
    w.key("errors");
    w.integer(status.rules->errors);
    w.end_object();
  } else {
    w.null();
  }
  w.key("shape");
  if (status.shape) {
    w.begin_object();
    w.key("finished_unix_ms");
    w.integer(status.shape->finished_unix_ms);
    w.key("named");
    w.boolean(status.shape->named);
    w.end_object();
  } else {
    w.null();
  }
  w.key("last_scan_saved");
  w.boolean(status.last_scan_saved);
  w.key("ssh_sources");
  w.boolean(ssh_sources);
  if (ssh_bundle_missing) {
    w.key("ssh_bundle_missing");
    w.boolean(true);
  }
  w.end_object();
  return w.text();
}

std::string shape_body(const ShapeMap& map, double width, double height) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("finished_unix_ms");
  w.integer(map.finished_unix_ms);
  w.key("w");
  w.tenths(width);
  w.key("h");
  w.tenths(height);
  w.key("rects");
  w.begin_array();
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
  w.key("labels");
  w.begin_object();
  for (const auto& [block, name] : map.labels) {
    w.key(std::to_string(block));
    w.string(name);
  }
  w.end_object();
  w.end_object();
  return w.text();
}

namespace {

void write_cell(JsonWriter& w, const LiveItem& item) {
  w.begin_object();
  w.key("id");
  w.signed_integer(item.id);
  w.key("parent");
  w.signed_integer(item.parent);
  w.key("kind");
  w.integer(item.kind);
  w.key("size");
  w.integer(item.size);
  w.key("counted");
  w.integer(item.counted);
  w.key("state");
  w.integer(item.state);
  w.key("count");
  w.integer(item.count);
  w.key("group");
  w.signed_integer(item.group);
  if (!item.name.empty()) {
    w.key("name");
    w.string(item.name);
  }
  w.end_object();
}

}  // namespace

std::string scan_map_body(const ScanMap& map) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("revision");
  w.integer(map.revision);
  w.key("final");
  w.boolean(map.final);
  w.key("before");
  w.boolean(map.before);
  w.key("total");
  if (map.total) {
    w.integer(*map.total);
  } else {
    w.null();
  }
  w.key("cells");
  w.begin_array();
  for (const LiveItem& item : map.cells) write_cell(w, item);
  w.end_array();
  w.end_object();
  return w.text();
}

std::string scan_folder_body(const FolderMap& map) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("id");
  w.signed_integer(map.id);
  w.key("w");
  w.tenths(map.width);
  w.key("h");
  w.tenths(map.height);
  w.key("rects");
  w.begin_array();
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
