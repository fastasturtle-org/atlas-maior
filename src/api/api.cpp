#include "api/api.h"

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <string>
#include <system_error>
#include <unordered_set>

#include "api/delete_body.h"
#include "api/json_body.h"
#include "api/params.h"
#include "api/rules_body.h"
#include "api/search_body.h"
#include "api/set_parts.h"
#include "api/source_body.h"
#include "api/status_body.h"
#include "api/tree_body.h"
#include "query/breakdown.h"
#include "query/node.h"
#include "query/search.h"
#include "query/treemap.h"
#include "ssh/checks.h"
#include "util/parse_count.h"
#include "util/path_root.h"
#include "util/saturate.h"

namespace maior::api {
namespace {

using tree::NodeRef;
using tree::Tree;

// Zero means the page did not tag its request. Positive values must round-trip through JS.
constexpr std::uint64_t kMaxAttempt = (std::uint64_t{1} << 53) - 1;

Response bad_parameter(const Params& params) { return error(400, "bad_parameter", params.error()); }

Response no_node() { return error(404, "not_found", "no such item"); }

// N-hex, one low-bit-first digit per four members. Validate the entire mask before
// calling the backend, including unused high bits of the final digit.
std::optional<removal::MemberMask> member_mask(std::string_view text) {
  const auto dash = text.find('-');
  if (dash == text.npos || text.starts_with('0')) return std::nullopt;
  const auto count = parse_count(text.substr(0, dash));
  text.remove_prefix(dash + 1);
  if (!count || !*count || *count > removal::kMaxSetEntries || text.size() != (*count + 3) / 4)
    return std::nullopt;
  removal::MemberMask mask;
  mask.selected.reserve(static_cast<std::size_t>(*count));
  bool any = false;
  for (const char digit : text) {
    const auto bits = std::string_view("0123456789abcdef").find(digit);
    if (bits == text.npos) return std::nullopt;
    for (unsigned bit = 0; bit < 4; ++bit) {
      const bool selected = (bits & (std::size_t{1} << bit)) != 0;
      if (mask.selected.size() < *count)
        mask.selected.push_back(selected);
      else if (selected)
        return std::nullopt;
      any |= selected;
    }
  }
  if (!any) return std::nullopt;
  return mask;
}

// The node named by the "id" parameter; nullopt when it is not in the tree.
std::optional<NodeRef> node_param(Params& params, const Tree& tree) {
  const auto id = params.count("id", 0, tree::kNoNode.value() - 1);
  const NodeRef node(static_cast<std::uint32_t>(id));
  if (!params.ok() || !tree.contains(node)) return std::nullopt;
  return node;
}

// The folder named by the optional "id" parameter, the root without it; nullopt when it is not in
// the tree.
std::optional<NodeRef> folder_param(Params& params, const Tree& tree) {
  const auto id = params.count("id", 0, tree::kNoNode.value() - 1, 0);
  const NodeRef node(static_cast<std::uint32_t>(id));
  if (!params.ok() || !tree.contains(node)) return std::nullopt;
  return node;
}

// The members at or inside the node of a map of the set that have no rect, nor a place in a
// chain.
MapSet hidden_members(const Tree& tree, NodeRef node, const std::vector<tree::Cut>& cuts,
                      const query::SetLayout& layout, const query::TreemapResult& result,
                      std::uint64_t revision) {
  std::unordered_set<std::uint32_t> unseen;
  for (const tree::Cut& cut : cuts) unseen.insert(cut.node.value());
  const auto seen = [&](NodeRef rect) { unseen.erase(rect.value()); };
  for (const query::MapRect& rect : result.rects) seen(rect.node);
  for (const query::Chain& chain : result.chains) {
    for (const NodeRef member : chain.members) seen(member);
  }
  MapSet set{.revision = revision};
  for (const tree::Cut& cut : cuts) {
    if (!unseen.contains(cut.node.value())) continue;
    bool below = false;
    for (NodeRef up = cut.node; up != tree::kNoNode && !below; up = tree.parent(up)) {
      below = up == node;
    }
    if (!below) continue;
    ++set.hidden;
    set.hidden_allocated = saturating_add(set.hidden_allocated, layout.member_allocated(cut.node));
  }
  return set;
}

// Ages are counted to the end of the scan, so the map of one scan never changes by itself.
UnixTime age_reference(const ReadyScan& scan) {
  return to_unix_time(static_cast<std::int64_t>(scan.stats.finished_unix_ms / 1000));
}

Response get_node(const Request& request, const ReadyScan& scan, const Backend& backend) {
  Params params(request);
  const auto node = node_param(params, *scan.tree);
  if (!params.ok()) return bad_parameter(params);
  if (!node) return no_node();
  return json_response(200, node_body(scan, *node, backend));
}

Response get_resolve(const Request& request, const ReadyScan& scan, const Backend& backend) {
  Params params(request);
  const std::string_view path = params.text("path");
  if (!params.ok()) return bad_parameter(params);
  if (!starts_at_root(path)) return error(400, "bad_parameter", "'path' must be absolute");
  const auto node = query::resolve(*scan.tree, path);
  if (!node) return error(404, "not_found", "the path is not in the last scan");
  return json_response(200, node_body(scan, *node, backend));
}

Response get_search(const Request& request, const ReadyScan& scan) {
  Params params(request);
  const std::string_view text = params.text("q");
  const auto limit = params.count("limit", 1, kMaxSearchLimit, 50);
  const auto under = params.count("under", 0, tree::kNoNode.value() - 1, 0);
  if (!params.ok()) return bad_parameter(params);
  const query::SearchQuery query(text);
  if (text.size() > kMaxQueryBytes || query.characters() < 2) {
    return error(400, "bad_parameter", "'q' must have 2 characters to 256 bytes");
  }
  const NodeRef node(static_cast<std::uint32_t>(under));
  if (!scan.tree->contains(node)) return no_node();
  const auto result = query::search(*scan.tree, query, {.limit = limit, .under = node});
  return json_response(200, search_body(scan.id, *scan.tree, result));
}

Response bad_metric() {
  return error(400, "bad_parameter", "'metric' must be allocated, logical or files");
}

Response get_children(const Request& request, const ReadyScan& scan, const Backend& backend) {
  Params params(request);
  const Tree& tree = *scan.tree;
  const auto node = node_param(params, tree);
  const auto offset = params.count("offset", 0, UINT32_MAX, 0);
  const auto limit = params.count("limit", 0, kMaxLimit, 200);
  const auto metric = query::parse_metric(params.text("metric", "allocated"));
  if (!params.ok()) return bad_parameter(params);
  if (!metric) return bad_metric();
  if (!node) return no_node();
  const auto page = query::children_page(tree, *node, offset, limit, *metric);
  return json_response(200, children_body(scan, *node, *page, backend));
}

Response no_rules() { return error(404, "no_rules", "this server has no rules"); }

Response get_treemap(const Request& request, const ReadyScan& scan, const Backend& backend) {
  Params params(request);
  const Tree& tree = *scan.tree;
  const auto node = node_param(params, tree);
  query::TreemapRequest map{
      .width = params.decimal("w", 1, kMaxPixels),
      .height = params.decimal("h", 1, kMaxPixels),
      .min_px = params.decimal("min_px", 0, kMaxPixels, 2),
      .max_rects = params.count("max_rects", 1, kMaxRects, 50000),
      .collapse = params.count("collapse", 0, 1, 0) == 1,
  };
  if (request.param("label_w") || request.param("label_h")) {
    constexpr auto kMaxLabel = static_cast<std::uint64_t>(kMaxPixels);
    map.label_size =
        query::LabelSize{.width = static_cast<double>(params.count("label_w", 0, kMaxLabel, 0)),
                         .height = static_cast<double>(params.count("label_h", 0, kMaxLabel, 0))};
  }
  const auto metric = query::parse_metric(params.text("metric", "allocated"));
  const bool with_places = params.count("places", 0, 1, 0) == 1;
  const bool with_entities = params.count("entities", 0, 1, 0) == 1;
  const bool with_set = params.count("set", 0, 1, 0) == 1;
  if (!params.ok()) return bad_parameter(params);
  if (!metric) return bad_metric();
  if (with_set && !backend.review_enabled()) return delete_off();
  if (!node) return no_node();
  map.metric = *metric;
  map.age_reference = age_reference(scan);
  std::optional<SetView> set;
  std::vector<tree::Cut> cuts;
  std::optional<query::SetLayout> layout;
  if (with_set) {
    auto view = backend.delete_set(false);
    if (!view) return delete_refused(view.error());
    set = std::move(*view);
    cuts = set_cuts(*set, scan);
    layout.emplace(tree, *metric, cuts);
    map.set = &*layout;
  }
  // Keep the rules and names alive through serialization, even if a new match finishes.
  const auto rules = with_places ? backend.rules_state() : nullptr;
  if (with_places && !rules) return no_rules();
  const query::TreemapResult result = query::treemap(tree, *node, map);
  std::optional<MapSet> shown_set;
  if (set) shown_set = hidden_members(tree, *node, cuts, *layout, result, set->revision);
  return json_response(
      200, treemap_body(scan, *node, map, result, rules.get(), with_entities, shown_set));
}

Response get_breakdown(const Request& request, const ReadyScan& scan) {
  Params params(request);
  const Tree& tree = *scan.tree;
  const auto node = node_param(params, tree);
  if (!params.ok()) return bad_parameter(params);
  if (!node) return no_node();
  const auto sums = query::breakdown(tree, *node, scan.file_groups->of(tree), age_reference(scan));
  return json_response(200, breakdown_body(scan, *node, sums));
}

Response rules_revision(const std::expected<std::uint64_t, RulesRefusal>& done) {
  if (!done) return rules_refused(done.error());
  return revision_body(*done);
}

// The node pinned to a scan for an action; nullopt after a bad parameter.
struct NodeOfScan {
  std::uint64_t scan = 0;
  NodeRef node;
};

std::optional<NodeOfScan> node_of_scan(Params& params) {
  const auto id = params.count("id", 0, tree::kNoNode.value() - 1);
  const auto scan = params.count("scan", 0, UINT64_MAX);
  if (!params.ok()) return std::nullopt;
  return NodeOfScan{.scan = scan, .node = NodeRef(static_cast<std::uint32_t>(id))};
}

constexpr std::string_view kTreesPrefix = "/api/v1/trees/";

// Routes of the server, not of a tree: a host tree does not pass them on.
bool server_route(std::string_view path) {
  return path == "/api/v1/sources" || path.starts_with("/api/v1/sources/") ||
         path == "/api/v1/ssh/hosts" || path == "/api/v1/set/mark-drive-folder";
}

Response no_tree() { return error(404, "no_tree", "no open tree has this id"); }

Response source_refused(const SourceRefusal& refusal) {
  switch (refusal.error) {
    case SourceError::bad_host:
      return error(400, "bad_host", refusal.message);
    case SourceError::bad_parameter:
      return error(400, "bad_parameter", refusal.message);
    case SourceError::not_supported:
      return error(501, "not_supported", refusal.message);
    case SourceError::too_many:
      return error(409, "too_many", refusal.message);
    case SourceError::no_tree:
      return error(404, "no_tree", refusal.message);
    case SourceError::connected:
      return error(409, "connected", refusal.message);
    case SourceError::failed:
      return error(500, "open_failed", refusal.message);
  }
  return error(500, "internal", refusal.message);
}

Response hosts_off() { return error(501, "not_supported", "this server opens no SSH host"); }

}  // namespace

Response Api::handle(const Request& request) const try {
  switch (check_access(rules_, request)) {
    case AccessCheck::allowed:
      break;
    case AccessCheck::bad_host:
      return error(403, "forbidden", "wrong Host header");
    case AccessCheck::bad_origin:
      return error(403, "forbidden", "requests from other sites are not allowed");
    case AccessCheck::bad_token:
      return error(403, "forbidden", "missing or wrong token");
  }
  return request.path.starts_with("/api/") ? handle_api(request) : handle_static(request);
} catch (const std::system_error&) {
  // Both HTTP and the SSH stream call this entry point on a worker thread.
  return error(500, "internal", "a system error prevented the server from handling the request");
}

Response Api::handle_static(const Request& request) const {
  if (request.method != "GET" && request.method != "HEAD") {
    return error(405, "method_not_allowed", "only GET");
  }
  if (auto file = static_file(assets_, request.path)) return std::move(*file);
  return Response{
      .status = 404, .content_type = "text/plain; charset=utf-8", .body = "not found\n"};
}

std::span<const Api::Route> Api::routes() {
  static constexpr std::array kRoutes{
      Route{"/api/v1/status", "GET", &Api::status},
      Route{"/api/v1/groups", "GET", &Api::groups},
      Route{"/api/v1/rescan", "POST", &Api::rescan},
      Route{"/api/v1/scan/mount", "POST", &Api::scan_mount},
      Route{"/api/v1/cache/forget", "POST", &Api::forget_cache},
      Route{"/api/v1/shape", "GET", &Api::shape},
      Route{"/api/v1/scan/cancel", "POST", &Api::cancel_scan},
      Route{"/api/v1/scan/map", "GET", &Api::scan_map},
      Route{"/api/v1/scan/folder", "GET", &Api::scan_folder},
      Route{"/api/v1/node", "GET", &Api::node},
      Route{"/api/v1/children", "GET", &Api::children},
      Route{"/api/v1/treemap", "GET", &Api::treemap},
      Route{"/api/v1/resolve", "GET", &Api::resolve},
      Route{"/api/v1/breakdown", "GET", &Api::breakdown},
      Route{"/api/v1/search", "GET", &Api::search},
      Route{"/api/v1/reveal", "POST", &Api::reveal},
      Route{"/api/v1/delete", "POST", &Api::start_delete},
      Route{"/api/v1/delete", "GET", &Api::delete_progress},
      Route{"/api/v1/set", "GET", &Api::set_view},
      Route{"/api/v1/set/add", "POST", &Api::set_add},
      Route{"/api/v1/set/mark-drive-folder", "POST", &Api::mark_drive_folder},
      Route{"/api/v1/set/keep", "POST", &Api::set_keep},
      Route{"/api/v1/set/remove", "POST", &Api::set_remove},
      Route{"/api/v1/set/unkeep", "POST", &Api::set_unkeep},
      Route{"/api/v1/set/clear", "POST", &Api::set_clear},
      Route{"/api/v1/set/undo", "POST", &Api::set_undo},
      Route{"/api/v1/set/delete", "POST", &Api::set_delete},
      Route{"/api/v1/set/delete", "GET", &Api::set_delete_progress},
      Route{"/api/v1/rules", "GET", &Api::rules_list},
      Route{"/api/v1/rules/groups", "GET", &Api::rules_list},
      Route{"/api/v1/rules/places", "GET", &Api::rules_places},
      Route{"/api/v1/rules/reload", "POST", &Api::rules_reload},
      Route{"/api/v1/rules/rule", "POST", &Api::rules_rule},
      Route{"/api/v1/sources", "GET", &Api::sources},
      Route{"/api/v1/sources/open", "POST", &Api::sources_open},
      Route{"/api/v1/sources/close", "POST", &Api::sources_close},
      Route{"/api/v1/ssh/hosts", "GET", &Api::ssh_hosts},
  };
  return kRoutes;
}

Response Api::handle_api(const Request& request) const {
  // For a host map the remote API owns the instance. Forward its guard unchanged.
  if (request.path.starts_with(kTreesPrefix)) return handle_tree(request);
  if (const auto instance = request.param("map_instance")) {
    if (*instance != instance_) return error(409, "map_replaced", "The map session changed.");
    Request local = request;
    if (std::erase_if(local.params,
                      [](const auto& pair) { return pair.first == "map_instance"; }) != 1)
      return error(400, "bad_parameter", "supply map_instance only once");
    return dispatch(local);
  }
  return dispatch(request);
}

Response Api::dispatch(const Request& request) const {
  std::string_view allowed;
  for (const Route& route : routes()) {
    if (route.path != request.path) continue;
    if (route.method == request.method) return (this->*route.handler)(request);
    allowed = route.method;
  }
  if (allowed.empty()) return error(404, "not_found", "no such endpoint");
  return error(405, "method_not_allowed", std::format("use {}", allowed));
}

Response Api::with_tree(const Request& request,
                        FunctionRef<Response(const ReadyScan&)> handler) const {
  const auto scan = backend_.ready();
  if (!scan) return error(503, "not_ready", "the first scan is not done yet");
  if (const auto wanted = request.param("scan")) {
    const auto id = parse_count(*wanted);
    if (!id) return error(400, "bad_parameter", "'scan' must be a whole number");
    if (*id != scan->id) return stale_scan(scan->id);
  }
  return handler(*scan);
}

Response Api::groups(const Request&) const { return json_response(200, groups_body()); }

Response Api::node(const Request& request) const {
  return with_tree(request,
                   [&](const ReadyScan& scan) { return get_node(request, scan, backend_); });
}

Response Api::children(const Request& request) const {
  return with_tree(request,
                   [&](const ReadyScan& scan) { return get_children(request, scan, backend_); });
}

Response Api::treemap(const Request& request) const {
  return with_tree(request,
                   [&](const ReadyScan& scan) { return get_treemap(request, scan, backend_); });
}

Response Api::resolve(const Request& request) const {
  return with_tree(request,
                   [&](const ReadyScan& scan) { return get_resolve(request, scan, backend_); });
}

Response Api::breakdown(const Request& request) const {
  return with_tree(request, [&](const ReadyScan& scan) { return get_breakdown(request, scan); });
}

Response Api::search(const Request& request) const {
  return with_tree(request, [&](const ReadyScan& scan) { return get_search(request, scan); });
}

Response Api::reveal(const Request& request) const {
  if (!backend_.reveal_enabled()) {
    return error(501, "not_supported", "this server cannot show a path in a file manager");
  }
  return with_tree(request, [&](const ReadyScan& scan) {
    Params params(request);
    const auto node = node_param(params, *scan.tree);
    if (!params.ok()) return bad_parameter(params);
    if (!node) return no_node();
    if (!backend_.reveal(scan.tree->path(*node))) {
      return error(500, "reveal_failed", "Finder could not show the path");
    }
    return Response{.status = 204};
  });
}

Response Api::start_delete(const Request& request) const {
  if (!backend_.delete_enabled()) return delete_off();
  Params params(request);
  const auto id = params.count("id", 0, tree::kNoNode.value() - 1);
  const auto scan = params.count("scan", 0, UINT64_MAX);
  const auto attempt = params.count("attempt", 1, kMaxAttempt, 0);
  if (!params.ok()) return bad_parameter(params);
  if (request.params.size() != (attempt ? 3u : 2u)) {
    return error(400, "bad_parameter", "supply id, scan and optional attempt once each");
  }
  const auto started =
      backend_.start_delete(scan, NodeRef(static_cast<std::uint32_t>(id)), attempt);
  if (!started) return delete_refused(started.error());
  return json_response(202, R"({"started":true})");
}

Response Api::delete_progress(const Request&) const {
  if (!backend_.delete_enabled()) return delete_off();
  return json_response(200, progress_body(backend_.delete_progress()));
}

Response Api::set_view(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const bool check = params.count("check", 0, 1, 0) == 1;
  if (!params.ok()) return bad_parameter(params);
  const auto view = backend_.delete_set(check);
  if (!view) return delete_refused(view.error());
  return json_response(200, set_body(backend_, *view));
}

Response Api::set_add(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto expected = params.count("revision", 0, UINT64_MAX);
  const auto target = node_of_scan(params);
  if (!target || !params.ok()) return bad_parameter(params);
  const auto done = backend_.add_to_set(target->scan, target->node, expected);
  return done ? edit_body(*done) : delete_refused(done.error());
}

Response Api::mark_drive_folder(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto expected = params.count("revision", 0, UINT64_MAX);
  const auto target = node_of_scan(params);
  if (!target || !params.ok()) return bad_parameter(params);
  if (request.params.size() != 3) {
    return error(400, "bad_parameter", "supply scan, id and revision once each");
  }
  const auto done = backend_.mark_drive_folder(target->scan, target->node, expected);
  return done ? edit_body(*done) : delete_refused(done.error());
}

Response Api::set_keep(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto expected = params.count("revision", 0, UINT64_MAX);
  const auto target = node_of_scan(params);
  if (!target || !params.ok()) return bad_parameter(params);
  const auto done = backend_.keep_in_set(target->scan, target->node, expected);
  return done ? edit_body(*done) : delete_refused(done.error());
}

Response Api::set_remove(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto expected = params.count("revision", 0, UINT64_MAX);
  if (!params.ok()) return bad_parameter(params);
  const auto selection = request.param("selection");
  if (request.params.size() != 2 || selection.has_value() == request.param("entry").has_value())
    return error(400, "bad_parameter", "supply revision and either entry or selection once each");
  if (selection) {
    auto mask = member_mask(*selection);
    if (!mask) return error(400, "bad_parameter", "invalid review selection");
    const auto done = backend_.remove_from_set(std::move(*mask), expected);
    return done ? remove_body(*done) : delete_refused(done.error());
  }
  const auto entries = params.counts("entry", 1, UINT64_MAX, kMaxRemoveEntries);
  if (!params.ok()) return bad_parameter(params);
  const auto done = backend_.remove_from_set(entries, expected);
  return done ? remove_body(*done) : delete_refused(done.error());
}

Response Api::set_unkeep(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto expected = params.count("revision", 0, UINT64_MAX);
  const auto entry = params.count("entry", 1, UINT64_MAX);
  if (!params.ok()) return bad_parameter(params);
  const auto revision = backend_.unkeep_in_set(entry, expected);
  return revision ? revision_body(*revision) : delete_refused(revision.error());
}

Response Api::set_clear(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto expected = params.count("revision", 0, UINT64_MAX);
  if (!params.ok()) return bad_parameter(params);
  const auto revision = backend_.clear_set(expected);
  return revision ? revision_body(*revision) : delete_refused(revision.error());
}

Response Api::set_undo(const Request& request) const {
  if (!backend_.review_enabled()) return delete_off();
  Params params(request);
  const auto revision = params.count("revision", 0, UINT64_MAX);
  if (!params.ok()) return bad_parameter(params);
  const auto done = backend_.undo_set(revision);
  return done ? revision_body(*done) : delete_refused(done.error());
}

Response Api::set_delete(const Request& request) const {
  if (!backend_.delete_enabled()) return delete_off();
  Params params(request);
  const auto scan = params.count("scan", 0, UINT64_MAX);
  const auto revision = params.count("revision", 0, UINT64_MAX);
  const auto attempt = params.count("attempt", 1, kMaxAttempt, 0);
  if (!params.ok()) return bad_parameter(params);
  if (request.params.size() != (attempt ? 3u : 2u)) {
    return error(400, "bad_parameter", "supply scan, revision and optional attempt once each");
  }
  const auto started = backend_.start_set_delete(scan, revision, attempt);
  if (!started) return delete_refused(started.error());
  return json_response(202, R"({"started":true})");
}

Response Api::set_delete_progress(const Request&) const {
  if (!backend_.delete_enabled()) return delete_off();
  return json_response(200, set_progress_body(backend_.set_delete_progress()));
}

Response Api::rules_list(const Request& request) const {
  const auto state = backend_.rules_state();
  if (!state) return no_rules();
  if (!request.param("id") && !request.param("scan")) {
    const auto scan = backend_.ready();
    return json_response(200, rules_body(*state, scan.get()));
  }
  return with_tree(request, [&](const ReadyScan& scan) {
    Params params(request);
    const auto folder = folder_param(params, *scan.tree);
    if (!params.ok()) return bad_parameter(params);
    if (!folder) return no_node();
    return json_response(200, rules_body(*state, &scan, *folder));
  });
}

Response Api::rules_places(const Request& request) const {
  const auto state = backend_.rules_state();
  if (!state) return no_rules();
  return with_tree(request, [&](const ReadyScan& scan) {
    Params params(request);
    const auto folder = folder_param(params, *scan.tree);
    PlacesQuery query{.offset = params.count("offset", 0, UINT32_MAX, 0),
                      .limit = params.count("limit", 1, kMaxLimit, 100),
                      .group = params.text("group", "")};
    if (!params.ok()) return bad_parameter(params);
    for (const auto& param : request.params) {
      const auto& key = param.first;
      if (key != "scan" && key != "id" && key != "offset" && key != "limit" && key != "group") {
        return error(400, "bad_parameter", "unknown places parameter");
      }
    }
    if (!folder) return no_node();
    query.folder = *folder;
    if (!state->index || state->index_scan != scan.id) {
      return error(409, "rules_pending", "Atlas Maior is still checking the rules; try again soon");
    }
    return json_response(200, places_body(*state, scan, query));
  });
}

Response Api::rules_reload(const Request&) const {
  if (!backend_.rules_state()) return no_rules();
  return revision_body(backend_.reload_rules());
}

Response Api::rules_rule(const Request& request) const {
  if (!backend_.rules_state()) return no_rules();
  Params params(request);
  const std::string_view rule = params.text("rule");
  const bool off = params.count("off", 0, 1) == 1;
  if (!params.ok()) return bad_parameter(params);
  return rules_revision(backend_.set_rule_off(rule, off));
}

Response Api::status(const Request&) const {
  return json_response(200, status_body(backend_.status(), build_, sources_ && sources_->enabled(),
                                        sources_ && sources_->bundle_missing(), instance_));
}

Response Api::rescan(const Request&) const {
  switch (backend_.start_rescan()) {
    case RescanStart::started:
      break;
    case RescanStart::scan_running:
      return error(409, "scan_running", "a scan is running; wait for it to finish");
    case RescanStart::delete_running:
      return error(409, "delete_running", "a delete is running; wait for it to finish");
  }
  return json_response(202, R"({"started":true})");
}

Response Api::scan_mount(const Request& request) const {
  Params params(request);
  const auto target = node_of_scan(params);
  if (!target) return bad_parameter(params);
  if (request.params.size() != 2)
    return error(400, "bad_parameter", "supply scan and id once each");
  switch (backend_.start_mount(target->scan, target->node)) {
    case MountStart::started:
      return json_response(202, R"({"started":true})");
    case MountStart::scan_running:
      return error(409, "scan_running", "a scan is running; wait for it to finish");
    case MountStart::delete_running:
      return error(409, "delete_running", "a delete is running; wait for it to finish");
    case MountStart::not_ready:
      return error(503, "not_ready", "the first scan is not done yet");
    case MountStart::stale_scan:
      if (const auto current = backend_.ready()) return stale_scan(current->id);
      return error(503, "not_ready", "the first scan is not done yet");
    case MountStart::not_found:
      return no_node();
    case MountStart::not_mount:
      return error(409, "not_mount", "the item is not a skipped mount point");
    case MountStart::protected_mount:
      return error(409, "protected_mount", "this system mount cannot be scanned");
    case MountStart::unsupported:
      return error(501, "not_supported", "this server cannot scan additional mounts");
  }
  return error(500, "internal", "could not start the scan");
}

Response Api::forget_cache(const Request&) const {
  if (!backend_.forget_cache())
    return error(500, "forget_failed", "could not forget the last scan");
  return Response{.status = 204};
}

Response Api::shape(const Request& request) const {
  Params params(request);
  const double width = params.decimal("w", 1, kMaxPixels);
  const double height = params.decimal("h", 1, kMaxPixels);
  // As in the treemap: no label without label_w or label_h; a missing one of the two is 0.
  constexpr auto kMaxLabel = static_cast<std::uint64_t>(kMaxPixels);
  const bool labels = request.param("label_w") || request.param("label_h");
  const auto none = std::numeric_limits<double>::infinity();
  const auto label_w = labels ? double(params.count("label_w", 0, kMaxLabel, 0)) : none;
  const auto label_h = labels ? double(params.count("label_h", 0, kMaxLabel, 0)) : none;
  if (!params.ok()) return bad_parameter(params);
  const auto map = backend_.shape_map(width, height, label_w, label_h);
  if (!map) return error(404, "no_shape", "no shape of the last scan");
  return json_response(200, shape_body(*map, width, height));
}

Response Api::scan_map(const Request&) const {
  const auto map = backend_.scan_map();
  if (!map) return error(404, "no_scan_map", "no live map: no scan with a map runs");
  return json_response(200, scan_map_body(*map));
}

Response Api::scan_folder(const Request& request) const {
  Params params(request);
  const auto id = params.count("id", 0, std::uint64_t{1} << 40);
  const double width = params.decimal("w", 1, kMaxPixels);
  const double height = params.decimal("h", 1, kMaxPixels);
  if (!params.ok()) return bad_parameter(params);
  const auto map = backend_.scan_folder(static_cast<std::int64_t>(id), width, height);
  if (map) return json_response(200, scan_folder_body(*map));
  switch (map.error()) {
    case FolderRefusal::no_map:
      return error(404, "no_scan_map", "no live map: no scan with a map runs");
    case FolderRefusal::not_read:
      break;
    case FolderRefusal::too_large:
      return error(413, "too_large", "the folder has too many entries for an inner map");
    case FolderRefusal::busy: {
      Response busy = error(503, "busy", "other inner maps are being laid out; try again later");
      busy.headers.emplace_back("Retry-After", "1");
      return busy;
    }
  }
  return error(404, "not_read", "the walk has not read all of this folder");
}

Response Api::cancel_scan(const Request&) const {
  if (!backend_.cancel_scan()) return error(409, "no_scan", "no scan is running");
  return json_response(202, R"({"stopping":true})");
}

Response Api::handle_tree(const Request& request) const {
  const std::string_view rest = std::string_view(request.path).substr(kTreesPrefix.size());
  const std::size_t slash = rest.find('/');
  if (slash == std::string_view::npos) return error(404, "not_found", "no such endpoint");
  const std::string_view id = rest.substr(0, slash);
  const std::string_view route = rest.substr(slash + 1);
  if (!ssh::valid_tree_id(id)) return error(404, "not_found", "no such endpoint");
  if (route == "reconnect") {
    if (request.method != "POST") return error(405, "method_not_allowed", "use POST");
    if (sources_ == nullptr) return no_tree();
    const auto started = sources_->reconnect(id);
    if (!started) return source_refused(started.error());
    return json_response(202, R"({"started":true})");
  }
  const std::string local = std::format("/api/v1/{}", route);
  std::string_view allowed;
  for (const Route& known : routes()) {
    if (known.path != local || server_route(known.path)) continue;
    if (known.method == request.method) return tree_route(request, id, route);
    allowed = known.method;
  }
  if (allowed.empty()) return error(404, "not_found", "no such endpoint");
  return error(405, "method_not_allowed", std::format("use {}", allowed));
}

Response Api::tree_route(const Request& request, std::string_view id,
                         std::string_view route) const {
  if (sources_ == nullptr) return no_tree();
  const std::optional<RemoteInfo> remote = sources_->remote(id);
  if (!remote) return no_tree();
  if (route == "groups") return groups(request);
  if (route == "reveal") {
    return error(501, "not_supported", "a path on a host cannot be shown in a file manager here");
  }
  if (route != "status") return sources_->pass(id, route, request);
  if (remote->state != "ready") return json_response(200, remote_status_body(*remote, build_));
  Response answer = sources_->pass(id, route, request);
  if (answer.status == 502) {
    // The tunnel may have ended since: then its state says more than the 502.
    const std::optional<RemoteInfo> now = sources_->remote(id);
    if (!now) return no_tree();
    if (now->state != "ready") return json_response(200, remote_status_body(*now, build_));
  }
  if (answer.status != 200) return answer;
  auto merged = host_status_body(answer.body, *remote, build_);
  if (!merged) return error(502, "remote_bad_answer", "the host gave a status that is not JSON");
  return json_response(200, std::move(*merged));
}

Response Api::sources(const Request&) const {
  std::vector<SourceInfo> hosts;
  if (sources_ != nullptr) hosts = sources_->list();
  return json_response(200, sources_body(backend_.status().root_path, hosts));
}

Response Api::sources_open(const Request& request) const {
  if (sources_ == nullptr || !sources_->enabled()) return hosts_off();
  Params params(request);
  const std::string_view kind = params.text("kind");
  const std::string_view host = params.text("host");
  const std::string_view path = params.text("path", "~");
  if (!params.ok()) return bad_parameter(params);
  if (kind != "ssh") return error(400, "bad_parameter", "'kind' must be ssh");
  const auto opened = sources_->open(host, path);
  if (!opened) return source_refused(opened.error());
  return json_response(200, opened_body(*opened));
}

Response Api::sources_close(const Request& request) const {
  Params params(request);
  const std::string_view id = params.text("source");
  if (!params.ok()) return bad_parameter(params);
  if (sources_ == nullptr) return no_tree();
  const auto closed = sources_->close(id);
  if (!closed) return source_refused(closed.error());
  return Response{.status = 204};
}

Response Api::ssh_hosts(const Request&) const {
  std::vector<std::string> names;
  if (sources_ != nullptr && sources_->enabled()) names = sources_->host_names();
  return json_response(200, hosts_body(names));
}

}  // namespace maior::api
