#include "api/delete_body.h"

#include "api/json_body.h"
#include "api/rules_body.h"

namespace maior::api {
namespace {

std::string_view result_name(SetResult result) {
  switch (result) {
    case SetResult::added:
      return "added";
    case SetResult::kept:
      return "kept";
    case SetResult::present:
      return "present";
    case SetResult::inside:
      return "inside";
  }
  return "present";
}

std::string_view member_state_name(MemberState state) {
  switch (state) {
    case MemberState::waiting:
      return "waiting";
    case MemberState::removing:
      return "removing";
    case MemberState::removed:
      return "removed";
    case MemberState::skipped:
      return "skipped";
    case MemberState::failed:
      return "failed";
    case MemberState::not_reached:
      return "not_reached";
  }
  return "failed";
}

// The errors by cause: "permission_denied", "locked", and "other" for the rest; they add up to the
// errors.
void write_causes(JsonWriter& w, std::uint64_t errors, std::uint64_t denied, std::uint64_t locked) {
  w.key("causes");
  w.begin_object();
  w.key("permission_denied");
  w.integer(denied);
  w.key("locked");
  w.integer(locked);
  w.key("other");
  w.integer(errors >= denied + locked ? errors - denied - locked : 0);
  w.end_object();
}

void write_counts(JsonWriter& w, std::string_view key, std::uint64_t files, std::uint64_t bytes) {
  w.key(key);
  w.begin_object();
  w.key("files");
  w.integer(files);
  w.key("bytes");
  w.integer(bytes);
  w.end_object();
}

void write_attempt(JsonWriter& w, std::uint64_t attempt, bool busy) {
  if (attempt) {
    w.key("attempt");
    w.integer(attempt);
  }
  if (busy) {
    w.key("busy");
    w.boolean(true);
  }
}

}  // namespace

std::string_view delete_state_name(DeleteState state) {
  switch (state) {
    case DeleteState::idle:
      return "idle";
    case DeleteState::confirming:
      return "confirming";
    case DeleteState::removing:
      return "removing";
    case DeleteState::done:
      return "done";
    case DeleteState::cancelled:
      return "cancelled";
    case DeleteState::failed:
      return "failed";
  }
  return "failed";
}

Response delete_off() {
  return error(403, "delete_off", "delete is off; start maior with --allow-delete");
}

Response delete_refused(const DeleteRefusal& refusal) {
  switch (refusal.error) {
    case DeleteError::off:
      return delete_off();
    case DeleteError::delete_running:
      return error(409, "delete_running", refusal.message);
    case DeleteError::scan_running:
      return error(409, "scan_running", refusal.message);
    case DeleteError::not_ready:
      return error(503, "not_ready", refusal.message);
    case DeleteError::stale_scan:
      return stale_scan(refusal.scan_id);
    case DeleteError::not_found:
      return error(404, "not_found", refusal.message);
    case DeleteError::protected_item:
      return error(409, "protected", refusal.message);
    case DeleteError::changed:
      return error(409, "changed", refusal.message);
    case DeleteError::not_in_set:
      return error(409, "not_in_set", refusal.message);
    case DeleteError::set_full:
      return error(409, "set_full", refusal.message);
    case DeleteError::set_empty:
      return error(409, "set_empty", refusal.message);
    case DeleteError::stale_revision:
      return error(409, "stale_revision", refusal.message);
    case DeleteError::set_unavailable:
      return error(503, "set_unavailable", refusal.message);
    case DeleteError::nothing_to_undo:
      return error(409, "nothing_to_undo", refusal.message);
  }
  return error(409, "changed", refusal.message);
}

std::string progress_body(const DeleteProgress& progress) {
  const bool idle = progress.state == DeleteState::idle;
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("state");
  w.string(delete_state_name(progress.state));
  write_attempt(w, progress.attempt, progress.busy);
  w.key("id");
  if (idle) {
    w.null();
  } else {
    w.integer(progress.node.value());
  }
  w.key("scan_id");
  if (idle) {
    w.null();
  } else {
    w.integer(progress.scan_id);
  }
  write_optional_string(w, "path", !idle, progress.path);
  w.key("total");
  w.begin_object();
  w.key("files");
  w.integer(progress.total_files);
  w.key("bytes");
  w.integer(progress.total_bytes);
  w.end_object();
  w.key("removed");
  w.begin_object();
  w.key("files");
  w.integer(progress.removed_files);
  w.key("bytes");
  w.integer(progress.removed_bytes);
  w.end_object();
  write_optional_string(w, "current", !progress.current.empty(), progress.current);
  w.key("errors");
  w.integer(progress.errors);
  write_causes(w, progress.errors, progress.denied, progress.locked);
  w.key("messages");
  w.begin_array();
  for (const std::string& message : progress.messages) w.string(message);
  w.end_array();
  write_optional_string(w, "problem", progress.problem.has_value(), progress.problem.value_or(""));
  write_optional_string(w, "log_error", progress.log_error.has_value(),
                        progress.log_error.value_or(""));
  w.key("result");
  if (progress.new_scan_id) {
    w.begin_object();
    w.key("scan_id");
    w.integer(*progress.new_scan_id);
    w.key("parent_id");
    write_wire_id(w, progress.parent);
    w.end_object();
  } else {
    w.null();
  }
  w.key("rescan");
  w.boolean(progress.rescan);
  w.key("elapsed_ms");
  w.integer(progress.elapsed_ms);
  w.end_object();
  return w.text();
}

namespace {

struct Review {
  const SetView& view;
  const rules::Index* index;
};

void write_members(JsonWriter& w, const Review& review) {
  const auto& [view, index] = review;
  w.begin_array();
  for (const SetMember& member : view.members) {
    w.begin_object();
    w.key("entry");
    w.integer(member.entry);
    w.key("path");
    w.string(member.path);
    if (member.owner_reviewed) {
      w.key("owner_reviewed");
      w.boolean(true);
    }
    write_node_id(w, "id", member.node);
    if (member.paused_node != tree::kNoNode) write_node_id(w, "paused_id", member.paused_node);
    w.key("kind");
    if (member.node == tree::kNoNode) {
      w.null();
    } else {
      w.integer(member.dir ? 1 : 0);
    }
    w.key("allocated");
    w.integer(member.allocated);
    w.key("files");
    w.integer(member.files);
    w.key("kept_allocated");
    w.integer(member.kept_allocated);
    write_optional_string(w, "changed", member.changed.has_value(), member.changed.value_or(""));
    w.key("rule");
    const rules::Match* own =
        index != nullptr && member.node != tree::kNoNode ? index->find(member.node) : nullptr;
    if (own != nullptr) {
      const rules::CompiledRule& rule = index->rules().rule(own->rule);
      w.begin_object();
      w.key("id");
      w.string(rule.id);
      write_rule_title(w, *rule.source);
      w.end_object();
    } else {
      w.null();
    }
    w.key("kept");
    w.begin_array();
    for (const SetKept& kept : member.kept) {
      w.begin_object();
      w.key("entry");
      w.integer(kept.entry);
      w.key("path");
      w.string(kept.path);
      write_node_id(w, "id", kept.node);
      w.key("allocated");
      w.integer(kept.allocated);
      w.key("files");
      w.integer(kept.files);
      write_optional_string(w, "changed", kept.changed.has_value(), kept.changed.value_or(""));
      write_optional_string(w, "unsure", kept.unsure.has_value(), kept.unsure.value_or(""));
      w.end_object();
    }
    w.end_array();
    w.end_object();
  }
  w.end_array();
}

void write_warnings(JsonWriter& w, const Review& review) {
  w.begin_array();
  for (const std::string& warning : review.view.warnings) w.string(warning);
  w.end_array();
}

// This table is both the encoding and the allowlist. Adding a public property
// here exposes it to both clients without forwarding unrelated envelope keys.
struct ReviewField {
  std::string_view key;
  void (*write)(JsonWriter&, const Review&);
  bool SetView::* present_if = nullptr;
};

constexpr ReviewField kReviewFields[] = {
    {"scan_id",
     [](JsonWriter& w, const Review& r) {
       if (r.view.scan_id == 0)
         w.null();
       else
         w.integer(r.view.scan_id);
     }},
    {"revision", [](JsonWriter& w, const Review& r) { w.integer(r.view.revision); }},
    {"places", [](JsonWriter& w, const Review& r) { w.integer(r.view.members.size()); }},
    {"present", [](JsonWriter& w, const Review& r) { w.integer(r.view.present); }},
    {"allocated", [](JsonWriter& w, const Review& r) { w.integer(r.view.allocated); }},
    {"files", [](JsonWriter& w, const Review& r) { w.integer(r.view.files); }},
    {"kept", [](JsonWriter& w, const Review& r) { w.integer(r.view.kept); }},
    {"hard_links", [](JsonWriter& w, const Review&) { w.boolean(true); }, &SetView::hard_links},
    {"members", write_members},
    {"warnings", write_warnings},
};

}  // namespace

void write_set_fields(JsonWriter& writer, const Backend& backend, const SetView& view) {
  const auto rules = backend.rules_state();
  const Review review{view, rules ? rules->index_for(view.scan_id) : nullptr};
  for (const auto& field : kReviewFields) {
    if (field.present_if && !(view.*field.present_if)) continue;
    writer.key(field.key);
    field.write(writer, review);
  }
}

std::string set_body(const Backend& backend, const SetView& view) {
  JsonWriter writer(kCompact);
  writer.begin_object();
  write_set_fields(writer, backend, view);
  writer.end_object();
  return writer.text();
}

bool copy_set_fields(JsonWriter& writer, const JsonValue& reply) {
  for (const auto& field : kReviewFields) {
    const auto* value = reply.find(field.key);
    if (!value) {
      if (field.present_if) continue;
      return false;
    }
    writer.key(field.key);
    write_json(writer, *value);
  }
  return true;
}

Response edit_body(const SetEditDone& done) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("result");
  w.string(result_name(done.result));
  w.key("absorbed");
  w.integer(done.absorbed);
  w.key("revision");
  w.integer(done.revision);
  w.end_object();
  return json_response(200, w.text());
}

Response remove_body(const SetRemoveDone& done) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("removed");
  w.integer(done.removed);
  w.key("revision");
  w.integer(done.revision);
  w.end_object();
  return json_response(200, w.text());
}

std::string set_progress_body(const SetDeleteProgress& progress) {
  const bool idle = progress.state == DeleteState::idle;
  std::uint64_t removed_files = 0;
  std::uint64_t removed_bytes = 0;
  for (const MemberProgress& member : progress.members) {
    removed_files += member.removed_files;
    removed_bytes += member.removed_bytes;
  }
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("state");
  w.string(delete_state_name(progress.state));
  write_attempt(w, progress.attempt, progress.busy);
  w.key("scan_id");
  if (idle) {
    w.null();
  } else {
    w.integer(progress.scan_id);
  }
  w.key("total");
  w.begin_object();
  w.key("places");
  w.integer(progress.members.size());
  w.key("files");
  w.integer(progress.total_files);
  w.key("bytes");
  w.integer(progress.total_bytes);
  w.end_object();
  write_counts(w, "removed", removed_files, removed_bytes);
  w.key("current");
  if (progress.current) {
    w.integer(*progress.current);
  } else {
    w.null();
  }
  w.key("members");
  w.begin_array();
  for (const MemberProgress& member : progress.members) {
    w.begin_object();
    w.key("path");
    w.string(member.path);
    w.key("state");
    w.string(member_state_name(member.state));
    write_optional_string(w, "reason", member.reason.has_value(), member.reason.value_or(""));
    write_counts(w, "estimate", member.estimate_files, member.estimate_bytes);
    write_counts(w, "removed", member.removed_files, member.removed_bytes);
    w.key("errors");
    w.integer(member.errors);
    write_causes(w, member.errors, member.denied, member.locked);
    w.key("messages");
    w.begin_array();
    for (const std::string& message : member.messages) w.string(message);
    w.end_array();
    w.end_object();
  }
  w.end_array();
  w.key("errors");
  w.integer(progress.errors);
  write_causes(w, progress.errors, progress.denied, progress.locked);
  write_optional_string(w, "problem", progress.problem.has_value(), progress.problem.value_or(""));
  write_optional_string(w, "log_error", progress.log_error.has_value(),
                        progress.log_error.value_or(""));
  w.key("result");
  if (progress.new_scan_id) {
    w.begin_object();
    w.key("scan_id");
    w.integer(*progress.new_scan_id);
    w.end_object();
  } else {
    w.null();
  }
  w.key("rescan");
  w.boolean(progress.rescan);
  w.key("elapsed_ms");
  w.integer(progress.elapsed_ms);
  w.end_object();
  return w.text();
}

}  // namespace maior::api
