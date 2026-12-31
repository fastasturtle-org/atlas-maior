#include "cli/summary_json.h"

namespace maior::cli {
namespace {

void write_totals(JsonWriter& json, const Totals& totals) {
  json.integer("allocated", totals.allocated);
  json.integer("logical", totals.logical);
  json.integer("files", totals.files);
  json.integer("dirs", totals.dirs);
}

}  // namespace

void write_summary(JsonWriter& json, const Summary& s) {
  json.begin_object();
  json.string("path", s.path);
  if (s.reader) {
    json.string("reader", *s.reader == ScanReader::mft ? "mft" : "walk");
    if (*s.reader == ScanReader::mft) {
      json.number("approval_ms", s.approval_ms);
    }
    json.key("fallback");
    if (s.fallback.empty())
      json.null();
    else
      json.string(s.fallback);
  }
  json.number("elapsed_ms", s.elapsed_ms);
  if (s.shared_clones) {
    json.boolean("shared_clones", true);
  }
  if (s.system_slept) {
    json.boolean("system_slept", true);
  }
  if (s.usage) {
    json.begin_object("usage");
    json.number("user_ms", s.usage->user_ms);
    json.number("system_ms", s.usage->system_ms);
    json.integer("peak_memory_bytes", s.usage->peak_memory_bytes);
    json.end_object();
  }
  json.begin_object("root");
  write_totals(json, s.root);
  json.end_object();
  json.begin_object("root_own");
  write_totals(json, s.root_own);
  json.end_object();

  json.begin_array("children");
  for (const ChildSummary& child : s.children) {
    json.begin_object();
    json.string("name", child.name);
    write_totals(json, child.totals);
    json.end_object();
  }
  json.end_array();

  if (s.largest_files) {
    json.begin_array("largest_files");
    for (const FileSummary& file : *s.largest_files) {
      json.begin_object();
      json.string("path", file.path);
      json.integer("allocated", file.allocated);
      json.end_object();
    }
    json.end_array();
  }

  json.integer("error_count", s.errors.size());
  json.begin_array("errors");
  for (const ErrorSummary& error : s.errors) {
    json.begin_object();
    json.string("kind", error.kind);
    json.string("path", error.path);
    json.string("message", error.message);
    json.end_object();
  }
  json.end_array();
  if (!s.warnings.empty()) {
    json.begin_array("warnings");
    for (const std::string& warning : s.warnings) json.string(warning);
    json.end_array();
  }
  json.end_object();
}

namespace {

std::optional<Totals> read_totals(const JsonValue* value) {
  JsonFields fields(value);
  const Totals totals{
      .allocated = fields.count("allocated"),
      .logical = fields.count("logical"),
      .files = fields.count("files"),
      .dirs = fields.count("dirs"),
  };
  return fields.ok() ? std::optional(totals) : std::nullopt;
}

const JsonValue::Array* array_of(const JsonValue* value) {
  return value != nullptr ? value->array() : nullptr;
}

}  // namespace

std::optional<Summary> read_summary(const JsonValue& value) {
  JsonFields fields(&value);
  Summary s;
  s.path = fields.text("path");
  s.elapsed_ms = fields.number("elapsed_ms");
  if (fields.optional("reader")) {
    const auto reader = fields.text("reader");
    if (reader != "walk" && reader != "mft") return std::nullopt;
    s.reader = reader == "mft" ? ScanReader::mft : ScanReader::walk;
    if (fields.optional("fallback")) s.fallback = fields.text("fallback");
    if (fields.optional("approval_ms")) s.approval_ms = fields.number("approval_ms");
  }
  if (fields.optional("shared_clones")) s.shared_clones = fields.boolean("shared_clones");
  if (fields.optional("system_slept") != nullptr) s.system_slept = fields.boolean("system_slept");
  if (const JsonValue* usage_value = fields.optional("usage")) {
    JsonFields usage(usage_value);
    s.usage = CpuUsage{
        .user_ms = usage.number("user_ms"),
        .system_ms = usage.number("system_ms"),
        .peak_memory_bytes = usage.count("peak_memory_bytes"),
    };
    if (!usage.ok()) return std::nullopt;
  }
  const auto root = read_totals(fields.get("root"));
  const auto root_own = read_totals(fields.get("root_own"));
  const auto* children = array_of(fields.get("children"));
  const auto* errors = array_of(fields.get("errors"));
  if (!fields.ok() || !root || !root_own || children == nullptr || errors == nullptr) {
    return std::nullopt;
  }
  s.root = *root;
  s.root_own = *root_own;

  for (const JsonValue& item : *children) {
    JsonFields child(&item);
    const auto totals = read_totals(&item);
    s.children.push_back({.name = child.text("name"), .totals = totals.value_or(Totals{})});
    if (!child.ok() || !totals) return std::nullopt;
  }
  if (const JsonValue* files_value = fields.optional("largest_files")) {
    const auto* files = files_value->array();
    if (files == nullptr) return std::nullopt;
    s.largest_files.emplace();
    for (const JsonValue& item : *files) {
      JsonFields file(&item);
      s.largest_files->push_back({.path = file.text("path"), .allocated = file.count("allocated")});
      if (!file.ok()) return std::nullopt;
    }
  }
  for (const JsonValue& item : *errors) {
    JsonFields error(&item);
    s.errors.push_back(
        {.kind = error.text("kind"), .path = error.text("path"), .message = error.text("message")});
    if (!error.ok()) return std::nullopt;
  }
  if (const JsonValue* warnings = fields.optional("warnings")) {
    const auto* items = warnings->array();
    if (items == nullptr) return std::nullopt;
    for (const JsonValue& item : *items) {
      if (item.string() == nullptr) return std::nullopt;
      s.warnings.push_back(*item.string());
    }
  }
  return s;
}

}  // namespace maior::cli
