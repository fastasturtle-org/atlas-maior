#include "cli/review_command.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <utility>
#include <vector>

#include "api/delete_body.h"
#include "query/node.h"
#include "removal/dialog.h"
#include "util/json.h"
#include "util/json_value.h"
#include "util/utf8.h"

namespace maior::cli {
namespace {

namespace fs = std::filesystem;

int exit_code(std::string_view code) {
  if (code == "bad_request" || code == "ambiguous_tree") return 2;
  if (code == "no_session") return 3;
  if (code == "not_found") return 4;
  if (code == "not_ready" || code == "scan_running") return 5;
  if (code == "bad_response" || code == "set_unavailable" || code == "review_busy") return 1;
  if (code == "outcome_unknown") return 7;
  return 6;
}

std::unexpected<SessionError> problem(std::string code, std::string message) {
  return std::unexpected(SessionError{exit_code(code), std::move(code), std::move(message)});
}

std::unexpected<SessionError> invalid_response() {
  return problem("bad_response", "The local review service returned an invalid answer.");
}

std::unexpected<SessionError> unconfirmed(const Session& session) {
  auto result = problem("outcome_unknown",
                        std::format("The request was sent and may still take effect. Check "
                                    "'maior set list --tree {} --json' before proposing again.",
                                    session.tree));
  result.error().tree = session.tree;
  result.error().scan = session.scan;
  return result;
}

// The caller decides what to mark. Following a link here, or shortening
// link/../x, could silently ask the server about a different item.
SessionResult<std::string> proposal_path(const std::string& path) {
  if (path.empty() || invalid_utf8_offset(path) != path.size())
    return problem("bad_request", "Expected a non-empty UTF-8 path.");
  const fs::path input(path);
  if ((input.has_root_name() &&
       (input.root_name().native().size() != 2 || !input.has_root_directory())) ||
      (input.has_root_directory() && !input.is_absolute()) ||
      std::ranges::any_of(input, [](const fs::path& part) { return part == ".."; }))
    return problem("bad_request", "Use a local path without '..' or an implicit drive folder.");
  std::error_code issue;
  auto full = (input.is_absolute() ? input : fs::current_path(issue) / input).lexically_normal();
  if (issue) return problem("not_found", "Cannot resolve the working directory.");
  if (!full.has_filename() && full.has_relative_path()) full = full.parent_path();
  auto text = full.generic_string();
  if (invalid_utf8_offset(text) != text.size())
    return problem("bad_request", "The complete path is not UTF-8.");
  return text;
}

SessionResult<Session> choose(const std::optional<Session>& selected,
                              std::vector<std::string>& paths) {
  std::vector<Session> available;
  if (selected) {
    available.push_back(*selected);
  } else {
    auto all = sessions();
    if (!all) return std::unexpected(all.error());
    available = std::move(*all);
  }
  if (available.empty())
    return problem("no_session", "No live local session. Use maior open <path>.");
  std::erase_if(available, [&](const Session& session) {
    return std::ranges::any_of(paths, [&](const auto& path) {
      return !query::parts_below(session.root, path).has_value();
    });
  });
  if (available.empty())
    return problem("not_found", "No selected local tree contains every requested path.");
  if (available.size() > 1)
    return problem("ambiguous_tree", "Several local roots match. Select one with --tree ID.");
  auto session = std::move(available.front());
  // Match the drive spelling used by the scan. The names below it stay exact.
  for (auto& path : paths) path.replace(0, session.root.size(), session.root);
  return session;
}

SessionResult<JsonValue> request(const Session& session, std::string_view body,
                                 std::span<const std::string> paths = {}) {
  const auto answer = send_session(session, body);
  if (!answer) {
    if (!paths.empty() && answer.error().error == "no_reply") return unconfirmed(session);
    return std::unexpected(answer.error());
  }
  const auto invalid = [&] { return paths.empty() ? invalid_response() : unconfirmed(session); };
  auto value = parse_json(*answer);
  if (!value || !value->object()) return invalid();
  JsonFields fields(&*value);
  if (fields.optional("error")) {
    auto code = fields.text("error");
    auto message = fields.text("message");
    if (!fields.ok() || code.empty() || fields.optional("results")) return invalid();
    SessionError refusal{exit_code(code), std::move(code), std::move(message)};
    if (fields.optional("path")) refusal.path = fields.text("path");
    if (fields.optional("scan_id")) refusal.scan = fields.count("scan_id");
    if (!fields.ok()) return invalid();
    return std::unexpected(std::move(refusal));
  }
  if (!paths.empty()) {
    const auto* results = fields.get("results");
    if (!results || !results->array() || results->array()->size() != paths.size() ||
        fields.count("scan_id") != session.scan)
      return invalid();
    bool changed = false;
    for (std::size_t i = 0; i < paths.size(); ++i) {
      JsonFields item(&results->array()->at(i));
      const auto result = item.text("result");
      if (item.text("path") != paths[i] ||
          (result != "added" && result != "present" && result != "inside" && result != "excluded" &&
           result != "duplicate"))
        return invalid();
      changed |= result == "added";
    }
    if (fields.count("revision") != *session.revision + (changed ? 1 : 0) || !fields.ok())
      return invalid();
  }
  return std::move(*value);
}

SessionResult<JsonValue> proposed(Session session, const std::vector<std::string>& paths) {
  constexpr std::string_view list = R"({"op":"set.list"})";
  if (paths.empty()) return request(session, list);
  if (!session.scan) return problem("not_ready", "The scan is not ready.");
  // The owner checks both versions when it opens the draft. Avoid resolving
  // every existing mark just to obtain a revision already in the probe.
  if (!session.revision) {
    auto current = request(session, list);
    if (!current) return current;
    JsonFields fields(&*current);
    if (!fields.optional("scan_id")) return problem("not_ready", "The scan is not ready.");
    const auto scan = fields.count("scan_id");
    session.revision = fields.count("revision");
    if (!fields.ok()) return invalid_response();
    if (scan != session.scan) return problem("stale_scan", "The scan changed during review.");
  }

  JsonWriter writer(JsonWriter::Style::compact);
  writer.begin_object();
  writer.key("op");
  writer.string("set.add");
  writer.key("scan_id");
  writer.integer(*session.scan);
  writer.key("revision");
  writer.integer(*session.revision);
  writer.key("paths");
  writer.begin_array();
  for (const auto& path : paths) writer.string(path);
  writer.end_array();
  writer.end_object();
  if (writer.text().size() > kMaxProposalJsonBytes)
    return problem("bad_request", "The batch exceeds the local request size limit.");
  return request(session, writer.text(), paths);
}

SessionResult<std::string> as_json(const Session& session, const JsonValue& value, bool add) {
  JsonWriter writer(JsonWriter::Style::compact);
  writer.begin_object();
  writer.key("schema");
  writer.string(add ? "maior.set.add/1" : "maior.set.list/1");
  writer.key("tree");
  writer.string(session.tree);
  writer.key("root_path");
  writer.string(session.root);
  if (add) {
    writer.key("review_required");
    writer.boolean(true);
    for (const auto key : {"scan_id", "revision", "results"}) {
      const auto* field = value.find(key);
      if (!field) return invalid_response();
      writer.key(key);
      write_json(writer, *field);
    }
  } else {
    JsonFields fields(&value);
    writer.key("review_enabled");
    writer.boolean(fields.boolean("review_enabled"));
    writer.key("delete_enabled");
    writer.boolean(fields.boolean("delete_enabled"));
    if (!fields.ok() || !api::copy_set_fields(writer, value)) return invalid_response();
  }
  writer.end_object();
  return writer.text();
}

SessionResult<std::string> as_text(const JsonValue::Array& items, bool add) {
  std::string text;
  for (const auto& item : items) {
    JsonFields fields(&item);
    const auto path = removal::shown_path(fields.text("path"));
    if (add) {
      text += std::format("{}  {}\n", fields.text("result"), path);
    } else {
      const auto* state = fields.optional("id")          ? "marked"
                          : fields.optional("paused_id") ? "paused"
                                                         : "missing";
      text += std::format("{}  {}\n", state, path);
      const auto* kept = fields.optional("kept");
      if (kept && kept->array()) {
        for (const auto& k : *kept->array()) {
          JsonFields inside(&k);
          text += std::format("  excluded  {}\n", removal::shown_path(inside.text("path")));
          if (!inside.ok()) return invalid_response();
        }
      }
    }
    if (!fields.ok()) return invalid_response();
  }
  if (add)
    text += "Review the list in Atlas Maior. No files were deleted.";
  else if (text.empty())
    text = "No marked items.";
  else
    text.pop_back();
  return text;
}

}  // namespace

SessionResult<std::string> review_command(const std::optional<Session>& selected,
                                          std::span<const std::string> paths, bool json) {
  std::vector<std::string> absolute;
  for (const auto& path : paths) {
    auto target = proposal_path(path);
    if (!target) return std::unexpected(target.error());
    absolute.push_back(std::move(*target));
  }
  const auto session = choose(selected, absolute);
  if (!session) return std::unexpected(session.error());
  if (session->state != "ready") return problem("not_ready", "Wait for a ready scan.");
  if (!session->review)
    return problem("review_off", "This session does not allow review proposals.");
  const auto value = proposed(*session, absolute);
  if (!value) return std::unexpected(value.error());
  const bool add = !absolute.empty();
  const auto* items = value->find(add ? "results" : "members");
  if (!items || !items->array()) return invalid_response();
  if (json) return as_json(*session, *value, add);
  return as_text(*items->array(), add);
}

}  // namespace maior::cli
