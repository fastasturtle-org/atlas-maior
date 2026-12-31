#include "server/agent_review.h"

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

#include "api/delete_body.h"
#include "api/json_body.h"
#include "query/node.h"
#include "removal/target.h"
#include "scan/session_io.h"
#include "server/service.h"
#include "util/json_value.h"
#include "util/path_root.h"

namespace maior::server {
namespace {

std::string problem(std::string_view code, std::string_view message, std::string_view path = {}) {
  JsonWriter writer(api::kCompact);
  writer.begin_object();
  writer.string("error", code);
  writer.string("message", message);
  if (!path.empty()) {
    writer.string("path", path);
  }
  writer.end_object();
  return writer.text();
}

bool plain(std::string_view path) {
  if (!full_path(path) || !removal::plain_path(path) || path.contains('\0')) return false;
  return root_size(path) != 3 || path.find_first_of("\\:", 3) == std::string_view::npos;
}

// Dir::open follows a link at the root. Start at the volume and open each component relative to
// its parent so a replacement of the scan root or any ancestor cannot lead outside the tree.
std::optional<os::Dir> open_root(std::string_view path) {
  if (!plain(path)) return std::nullopt;
  const auto prefix = root_size(path);
  auto dir = os::Dir::open(std::string(path.substr(0, prefix)));
  if (!dir) return std::nullopt;
  path.remove_prefix(prefix);
  while (!path.empty()) {
    const auto end = path.find('/');
    const std::string name(path.substr(0, end));
    dir = dir->open_at(name.c_str());
    if (!dir) return std::nullopt;
    if (end == std::string_view::npos) break;
    path.remove_prefix(end + 1);
  }
  return std::move(*dir);
}

bool same(const os::Dir& dir, const os::FileIdentity& expected) {
  const auto info = dir.info();
  return info && os::FileIdentity{info->dev, info->file_id} == expected;
}

// On a case-insensitive volume a lookup alone would accept a renamed entry.
// Check spelling once per parent in this batch. Only keep requested names,
// never a whole directory or a handle that might outlive its path.
class DiskNames {
 public:
  DiskNames(const tree::Tree& tree, std::span<const tree::NodeRef> nodes) {
    for (auto node : nodes) {
      while (node != tree::kRoot && node != tree::kNoNode) {
        const auto parent = tree.parent(node);
        if (!directories_[parent].missing.insert(tree.name(node)).second) break;
        node = parent;
      }
    }
  }

  bool exact(const os::Dir& dir, tree::NodeRef parent, std::string_view name) {
    auto& names = directories_.at(parent);
    if (!names.listed) {
      const auto listed = dir.read_names(SIZE_MAX, [&](std::string_view found, os::Kind) {
        names.missing.erase(found);
        return !names.missing.empty();
      });
      if (!listed) return false;
      names.listed = true;
    }
    return !names.missing.contains(name);
  }

 private:
  struct Directory {
    std::unordered_set<std::string_view> missing;
    bool listed = false;
  };
  std::map<tree::NodeRef, Directory> directories_;
};

std::optional<std::string> check_disk(const tree::Tree& tree, tree::NodeRef node,
                                      std::string_view path, std::string_view root,
                                      const os::FileIdentity& anchor,
                                      const std::vector<os::FileIdentity>& protected_ids,
                                      DiskNames& names) {
  const auto changed = [&] {
    return problem("changed", "The path changed or cannot be read.", path);
  };
  auto dir = open_root(root);
  if (!dir || !same(*dir, anchor) || tree.folder_identity(tree::kRoot) != anchor) return changed();
  const auto parents = tree.ancestors(node);
  std::size_t depth = 1;
  std::string_view rest = path.substr(root.size() + (is_root(root) ? 0 : 1));
  while (true) {
    const auto end = rest.find('/');
    const std::string name(rest.substr(0, end));
    if (!names.exact(*dir, parents.at(depth - 1), name)) return changed();
    const auto item = dir->stat_at(name);
    if (!item) return changed();
    const os::FileIdentity id{item->dev, item->file_id};
    if (item->dev != anchor.dev || item->mount_point || item->kind == os::Kind::symlink ||
        item->kind == os::Kind::other ||
        (item->kind == os::Kind::file && (item->link_count > 1 || tree.hard_link(node)))) {
      return problem("protected", "Links, aliases and mount points cannot be proposed.", path);
    }
    if (end == std::string_view::npos) {
      if (std::ranges::contains(protected_ids, id)) {
        return problem("protected", "This is a protected item under another name.", path);
      }
      if (!removal::matches_tree(*item, {.dir = tree.is_dir(node),
                                         .logical = tree.logical(node),
                                         .modified = tree.modified(node),
                                         .folder = tree.folder_identity(node)}))
        return changed();
      return std::nullopt;
    }
    if (item->kind != os::Kind::dir || depth >= parents.size() ||
        tree.folder_identity(parents[depth++]) != id)
      return changed();
    auto next = dir->open_at(name.c_str());
    if (!next || !same(*next, id)) return changed();
    dir = std::move(*next);
    rest.remove_prefix(end + 1);
  }
}

struct Proposal {
  const std::string* path;
  std::string_view result;
  removal::MarkKind kind = removal::MarkKind::unknown;
};

std::string_view add(removal::DeleteSet& set, const std::string& path, removal::MarkKind kind) {
  if (const auto* holder = set.holder(path)) {
    for (const auto& kept : holder->kept) {
      if (path == kept.path || removal::is_inside(path, kept.path)) return "excluded";
    }
    return "inside";
  }
  const auto edit = set.add(path, std::nullopt, kind);
  if (edit.change == removal::SetChange::full) return "full";
  return edit.change == removal::SetChange::added ? "added" : "present";
}

std::string results(std::uint64_t scan, std::uint64_t revision,
                    const std::vector<Proposal>& proposals) {
  JsonWriter writer(api::kCompact);
  writer.begin_object();
  writer.integer("scan_id", scan);
  writer.integer("revision", revision);
  writer.begin_array("results");
  for (const auto& item : proposals) {
    writer.begin_object();
    writer.string("path", *item.path);
    writer.string("result", item.result);
    writer.end_object();
  }
  writer.end_array();
  writer.end_object();
  return writer.text();
}

}  // namespace

std::optional<os::FileIdentity> Service::agent_root_identity(std::string_view root) {
  const auto dir = open_root(root);
  if (!dir) return std::nullopt;
  const auto info = dir->info();
  if (!info) return std::nullopt;
  return os::FileIdentity{info->dev, info->file_id};
}

std::string agent_review(Service& service, std::string_view request) {
  if (!service.agent_review_enabled()) {
    return problem("review_off", "This service does not accept local proposals.");
  }
  const auto invalid = [] {
    return problem("bad_request", "Expected set.list or a set.add batch.");
  };
  // Keep the parser independently bounded even when called without the local transport.
  if (request.size() > os::kMaxLocalRequest) return invalid();
  const auto data = parse_json(request);
  if (!data || !data->object()) return invalid();
  JsonFields fields(&*data);
  const auto op = fields.text("op");
  if (op == "set.list" && data->object()->size() == 1) {
    const auto status = service.scan_status();
    if (!status.ready) return problem("not_ready", "Wait for a ready scan.");
    if (status.scanning) return problem("scan_running", "Wait for the scan to finish.");
    const auto view = service.delete_set(false);
    if (!view) return api::delete_refused(view.error()).body;
    if (view->scan_id != status.ready->id) return api::stale_scan(view->scan_id).body;
    JsonWriter writer(api::kCompact);
    writer.begin_object();
    writer.boolean("review_enabled", status.review_enabled);
    writer.boolean("delete_enabled", status.delete_enabled);
    api::write_set_fields(writer, service, *view);
    writer.end_object();
    return writer.text();
  }
  if (op != "set.add" || data->object()->size() != 4) return invalid();
  const auto scan_id = fields.count("scan_id");
  const auto revision = fields.count("revision");
  const auto* paths = fields.get("paths");
  if (!fields.ok() || !paths->array() || paths->array()->empty() ||
      paths->array()->size() > kMaxProposalPaths)
    return invalid();

  auto draft = service.begin_marks(revision, Service::MarkTarget{scan_id, tree::kRoot});
  if (!draft) return api::delete_refused(draft.error()).body;
  const auto& tree = *draft->scan()->tree;
  const auto& root = service.root_path_;
  if (service.agent_root_identity(root) != service.agent_root_) {
    return problem("changed", "The scanned folder was replaced.");
  }
  const auto protected_ids = removal::protected_identities(service.places_);
  std::vector<std::string_view> requested;
  for (const auto& value : *paths->array()) {
    const auto* path = value.string();
    if (!path || !plain(*path)) return invalid();
    requested.push_back(*path);
  }
  const auto nodes = query::resolve_many(tree, requested);
  DiskNames names(tree, nodes);
  std::unordered_set<std::string_view> unique;
  std::vector<Proposal> proposals;
  std::vector<std::size_t> order;
  for (const auto& value : *paths->array()) {
    const auto* path = value.string();
    const auto node = nodes[proposals.size()];
    if (!unique.insert(*path).second) {
      proposals.push_back({path, "duplicate"});
      continue;
    }
    if (*path == root || is_root(*path)) {
      return problem("protected", "A scan or volume root cannot be proposed.", *path);
    }
    if (!removal::is_inside(*path, root)) {
      return problem("not_found", "The path is outside this tree.", *path);
    }
    if (node == tree::kNoNode || tree.path(node) != *path) {
      return problem("not_found", "No item with this exact path in the scan.", *path);
    }
    if (draft->scan()->overlaps_added_mount(*path))
      return problem("protected",
                     "A mounted folder, its contents and its parents cannot be proposed.", *path);
    if (Service::overlaps_paused(*draft->scan(), draft->set(), *path, node))
      return problem("changed", "Review the paused mark in To delete first.", *path);
    if (removal::drive_child(*path, service.places_)) {
      // Only an explicit path qualifies for the same ownership check as a manual mark.
      if (auto refusal = service.addable(tree, node, protected_ids)) {
        const auto code =
            refusal->error == api::DeleteError::protected_item ? "protected" : "changed";
        return problem(code, refusal->message, *path);
      }
    } else if (auto reason = service.protection(*path)) {
      return problem("protected", *reason, *path);
    }
    if (auto error =
            check_disk(tree, node, *path, root, *service.agent_root_, protected_ids, names)) {
      return *error;
    }
    order.push_back(proposals.size());
    proposals.push_back({path, {}, removal::mark_kind(tree.is_dir(node))});
  }
  // Parents first, so a covered path has the same result in either input order.
  std::ranges::stable_sort(order, {}, [&](std::size_t i) { return proposals[i].path->size(); });
  bool changed = false;
  for (auto index : order) {
    auto& proposal = proposals[index];
    proposal.result = add(draft->set(), *proposal.path, proposal.kind);
    if (proposal.result == "full") return problem("set_full", "The review list is full.");
    changed |= proposal.result == "added";
  }

  if (service.agent_root_identity(root) != service.agent_root_)
    return problem("changed", "The scanned folder was replaced.");
  const auto committed = service.commit_marks(
      *draft, changed ? Service::MarkWrite::change : Service::MarkWrite::unchanged);
  if (!committed) return api::delete_refused(committed.error()).body;
  return results(scan_id, *committed, proposals);
}

}  // namespace maior::server
