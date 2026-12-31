#include "server/scan_estimate.h"

#include <algorithm>
#include <chrono>

#include "server/state_file.h"
#include "util/json.h"
#include "util/json_value.h"
#include "util/path_root.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kFormat = 1;
constexpr std::size_t kMaxFileSize = 256 * 1024;

std::string to_json(const std::vector<SavedScan>& scans) {
  JsonWriter w;
  w.begin_object();
  w.key("format");
  w.integer(kFormat);
  w.key("scans");
  w.begin_array();
  for (const SavedScan& scan : scans) {
    w.begin_object();
    w.key("root");
    w.string(scan.root);
    w.key("files");
    w.integer(scan.files);
    w.key("dirs");
    w.integer(scan.dirs);
    w.key("allocated");
    w.integer(scan.allocated);
    w.key("finished_unix_ms");
    w.integer(scan.finished_unix_ms);
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text() + "\n";
}

}  // namespace

std::optional<fs::path> default_saved_scans_file() { return state_file("scans.json"); }

std::vector<SavedScan> load_saved_scans(const fs::path& file) {
  const auto text = os::read_private_file(file, kMaxFileSize);
  if (!text) return {};
  const auto json = parse_json(*text);
  if (!json) return {};
  JsonFields top(&*json);
  const std::uint64_t format = top.count("format");
  const JsonValue* list = top.get("scans");
  if (!top.ok() || format != kFormat || list->array() == nullptr) return {};
  std::vector<SavedScan> scans;
  for (const JsonValue& item : *list->array()) {
    JsonFields fields(&item);
    SavedScan scan{.root = fields.text("root"),
                   .files = fields.count("files"),
                   .dirs = fields.count("dirs"),
                   .allocated = fields.count("allocated"),
                   .finished_unix_ms = fields.count("finished_unix_ms")};
    if (!fields.ok() || !starts_at_root(scan.root)) return {};
    if (std::ranges::any_of(scans, [&](const SavedScan& s) { return s.root == scan.root; })) {
      continue;
    }
    scans.push_back(std::move(scan));
    if (scans.size() == kMaxSavedScans) break;
  }
  return scans;
}

std::expected<void, std::string> save_scan(const fs::path& file, const SavedScan& scan) {
  // These counts only improve the next estimate. Skip a sample if another writer stalls.
  const auto writer = lock_state_file(file, std::chrono::milliseconds(250));
  if (!writer) return std::unexpected(writer.error());
  std::vector<SavedScan> scans = load_saved_scans(file);
  std::erase_if(scans, [&](const SavedScan& s) { return s.root == scan.root; });
  scans.insert(scans.begin(), scan);
  if (scans.size() > kMaxSavedScans) scans.resize(kMaxSavedScans);
  return write_state_file(file, to_json(scans));
}

std::optional<os::VolumeNodes> volume_nodes_of(const std::string& path) {
  auto nodes = os::volume_nodes(path.c_str());
  if (!nodes) return std::nullopt;
  return std::move(*nodes);
}

std::optional<api::ExpectedItems> expected_items(const std::string& root,
                                                 const std::optional<SavedScan>& last,
                                                 const NodeProbe& probe) {
  if (last && last->root == root && last->files + last->dirs > 0) {
    return api::ExpectedItems{.items = last->files + last->dirs,
                              .source = api::ExpectedSource::last_scan};
  }
  if (!probe) return std::nullopt;
  const auto volume = probe(root);
  if (!volume || volume->mount_point != root) return std::nullopt;
  std::uint64_t items = volume->used;
  if (root == "/") {
    const auto data = probe(std::string(kDataVolume));
    if (data && data->mount_point == kDataVolume) items += data->used;
  }
  if (items == 0) return std::nullopt;
  return api::ExpectedItems{.items = items, .source = api::ExpectedSource::volume};
}

}  // namespace maior::server
