#include "cli/summary_json.h"

namespace maior::cli {
namespace {

void write_totals(JsonWriter& json, const Totals& totals) {
  json.key("allocated");
  json.integer(totals.allocated);
  json.key("logical");
  json.integer(totals.logical);
  json.key("files");
  json.integer(totals.files);
  json.key("dirs");
  json.integer(totals.dirs);
}

}  // namespace

void write_summary(JsonWriter& json, const Summary& s) {
  json.begin_object();
  json.key("path");
  json.string(s.path);
  if (s.reader) {
    json.key("reader");
    json.string(*s.reader == ScanReader::mft ? "mft" : "walk");
    if (*s.reader == ScanReader::mft) {
      json.key("approval_ms");
      json.number(s.approval_ms);
    }
    json.key("fallback");
    if (s.fallback.empty())
      json.null();
    else
      json.string(s.fallback);
  }
  json.key("elapsed_ms");
  json.number(s.elapsed_ms);
  if (s.shared_clones) {
    json.key("shared_clones");
    json.boolean(true);
  }
  if (s.system_slept) {
    json.key("system_slept");
    json.boolean(true);
  }
  if (s.usage) {
    json.key("usage");
    json.begin_object();
    json.key("user_ms");
    json.number(s.usage->user_ms);
    json.key("system_ms");
    json.number(s.usage->system_ms);
    json.key("peak_memory_bytes");
    json.integer(s.usage->peak_memory_bytes);
    json.end_object();
  }
  json.key("root");
  json.begin_object();
  write_totals(json, s.root);
  json.end_object();
  json.key("root_own");
  json.begin_object();
  write_totals(json, s.root_own);
  json.end_object();

  json.key("children");
  json.begin_array();
  for (const ChildSummary& child : s.children) {
    json.begin_object();
    json.key("name");
    json.string(child.name);
    write_totals(json, child.totals);
    json.end_object();
  }
  json.end_array();

  if (s.largest_files) {
    json.key("largest_files");
    json.begin_array();
    for (const FileSummary& file : *s.largest_files) {
      json.begin_object();
      json.key("path");
      json.string(file.path);
      json.key("allocated");
      json.integer(file.allocated);
      json.end_object();
    }
    json.end_array();
  }

  json.key("error_count");
  json.integer(s.errors.size());
  json.key("errors");
  json.begin_array();
  for (const ErrorSummary& error : s.errors) {
    json.begin_object();
    json.key("kind");
    json.string(error.kind);
    json.key("path");
    json.string(error.path);
    json.key("message");
    json.string(error.message);
    json.end_object();
  }
  json.end_array();
  if (!s.warnings.empty()) {
    json.key("warnings");
    json.begin_array();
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
