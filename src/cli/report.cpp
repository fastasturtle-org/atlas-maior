#include "cli/report.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <ranges>
#include <string_view>
#include <utility>

#include "cli/summary_json.h"
#include "scan/cross.h"
#include "util/json.h"
#include "util/utf8.h"

namespace maior::cli {
namespace {

constexpr std::size_t kErrorsShown = 20;

template <class... Args>
void add_line(std::string& out, std::format_string<Args...> format, Args&&... args) {
  std::format_to(std::back_inserter(out), format, std::forward<Args>(args)...);
  out += '\n';
}

void add_row(std::string& out, const Totals& totals, std::string_view name) {
  add_line(out, "  {:>10}  {:>10}  {:>10}  {:>8}  {}", human_size(totals.allocated),
           human_size(totals.logical), totals.files, totals.dirs, name);
}

void write_listings(JsonWriter& json, const ScanDiagnostics& d) {
  constexpr std::string_view keys[]{
      "dir_attribute_list", "dir_reparse",      "child_attribute_list",
      "child_extension",    "child_reparse",    "multiple_names",
      "dos_alias",          "other_link_count", "incomplete_child",
      "missing_row",        "usn_missing",      "usn_changed",
      "id_changed",         "parent_changed",   "type_changed",
      "name_changed",       "folder_identity",  "folder_modified",
      "unconfirmed_row",    "row_parent",       "row_limit",
      "invalid_name"};
  static_assert(std::size(keys) == kListingReasons);
  std::uint64_t elapsed_ns = 0, entries = 0, only = 0;
  json.key("listing_reasons");
  json.begin_object();
  for (std::size_t i = 0; i < kListingReasons; ++i) {
    const auto& count = d.listings.counts[i];
    if (!count.any) continue;
    json.key(keys[i]);
    json.begin_object();
    json.key("primary");
    json.integer(count.primary);
    json.key("any");
    json.integer(count.any);
    json.key("only");
    json.integer(count.only);
    json.key("entries");
    json.integer(count.entries);
    json.key("listing_ms");
    json.number(static_cast<double>(count.elapsed_ns) / 1e6);
    json.end_object();
    elapsed_ns += count.elapsed_ns;
    entries += count.entries;
    only += count.only;
  }
  json.end_object();
  json.key("multiple_reasons");
  json.integer(d.listed_dirs - only);
  json.key("listing_entries");
  json.integer(entries);
  json.key("listing_ms");
  json.number(static_cast<double>(elapsed_ns) / 1e6);
}

}  // namespace

std::string human_size(std::uint64_t bytes) {
  constexpr std::array<std::string_view, 6> kUnits = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
  if (bytes < 1024) return std::format("{} B", bytes);
  auto value = static_cast<double>(bytes);
  std::size_t unit = 0;
  while (value >= 1024.0 && unit < kUnits.size() - 1) {
    value /= 1024.0;
    ++unit;
  }
  return std::format("{:.1f} {}", value, kUnits[unit]);
}

std::string format_text(const Summary& s) {
  std::string out;
  add_line(out, "{}", to_utf8_lossy(s.path));
  add_line(out, "  size on disk  {:>10}  ({} bytes)", human_size(s.root.allocated),
           s.root.allocated);
  add_line(out, "  logical size  {:>10}  ({} bytes)", human_size(s.root.logical), s.root.logical);
  add_line(out, "  files         {:>10}", s.root.files);
  add_line(out, "  directories   {:>10}", s.root.dirs);
  if (s.shared_clones) {
    add_line(out, "Full APFS clones share the size on disk. Deleting one may free no space.");
  }
  out += '\n';
  add_line(out, "Children (largest size on disk first):");
  add_line(out, "  {:>10}  {:>10}  {:>10}  {:>8}  name", "on disk", "logical", "files", "dirs");
  for (const ChildSummary& child : s.children) {
    add_row(out, child.totals, to_utf8_lossy(child.name) + "/");
  }
  Totals own = s.root_own;
  own.dirs = 0;
  add_row(out, own, "(files in this directory)");

  if (s.largest_files) {
    out += '\n';
    add_line(out, "Largest files:");
    for (const FileSummary& file : *s.largest_files) {
      add_line(out, "  {:>10}  {}", human_size(file.allocated), to_utf8_lossy(file.path));
    }
  }
  out += '\n';
  add_line(out, "Errors: {}", s.errors.size());
  for (const ErrorSummary& error : s.errors | std::views::take(kErrorsShown)) {
    add_line(out, "  {}: {}", to_utf8_lossy(error.path), error.message);
  }
  if (s.errors.size() > kErrorsShown) {
    add_line(out, "  ... and {} more", s.errors.size() - kErrorsShown);
  }
  if (!s.skipped_mounts.empty()) {
    add_line(out, "Not scanned (other file systems): {}", s.skipped_mounts.size());
    for (const std::string& mount : s.skipped_mounts | std::views::take(kErrorsShown)) {
      add_line(out, "  {}; add {} to scan it", to_utf8_lossy(mount),
               cross_option(to_utf8_lossy(mount)));
    }
    if (s.skipped_mounts.size() > kErrorsShown) {
      add_line(out, "  ... and {} more", s.skipped_mounts.size() - kErrorsShown);
    }
  }
  if (s.usage) {
    add_line(out, "Elapsed: {:.3f} s (CPU: user {:.2f} s, system {:.2f} s; peak memory {})",
             s.elapsed_ms / 1000.0, s.usage->user_ms / 1000.0, s.usage->system_ms / 1000.0,
             human_size(s.usage->peak_memory_bytes));
  } else {
    add_line(out, "Elapsed: {:.3f} s", s.elapsed_ms / 1000.0);
  }
  if (s.system_slept) {
    add_line(out, "The elapsed time is invalid: the system slept during the scan.");
  }
  return out;
}

std::string format_json(const Summary& summary) {
  JsonWriter json;
  write_summary(json, summary);
  return json.text();
}

std::string format_diagnostics(const ScanOptions& options, const ScanResult& result, Span elapsed,
                               std::optional<std::uint64_t> peak) {
  const auto d = options.diagnostics ? *options.diagnostics : ScanDiagnostics{};
  const auto& root = result.root().total;
  const double elapsed_ms = elapsed.wall * 1000;
  JsonWriter json(JsonWriter::Style::compact);
  json.begin_object();
  json.key("requested_reader");
  json.string(options.reader == ScanReader::mft ? "mft" : "walk");
  json.key("reader");
  json.string(result.reader == ScanReader::mft ? "mft" : "walk");
  json.key("fallback");
  if (result.fallback.empty())
    json.null();
  else
    json.string(result.fallback);
  json.key("stage");
  json.string(d.stage);
  json.key("table_layout");
  json.string(d.layout);
  json.key("no_mft_timeout");
  json.boolean(options.no_mft_timeout);
  if (result.reader == ScanReader::walk) {
    json.key("threads");
    json.integer(options.threads.value_or(0) > 0 ? *options.threads : default_threads());
  }
  json.key("elapsed_ms");
  json.number(elapsed_ms);
  json.key("approval_ms");
  json.number(d.approval_ms);
  json.key("active_ms");
  json.number(std::max(0.0, elapsed_ms - d.approval_ms));
  json.key("mft_ms");
  json.number(d.mft_ms);
  json.key("table_ms");
  json.number(d.table_ms);
  json.key("index_ms");
  json.number(d.index_ms);
  json.key("scope_ms");
  json.number(d.scope_ms);
  json.key("walk_ms");
  json.number(d.walk_ms);
  json.key("indexed_dirs");
  json.integer(d.indexed_dirs);
  json.key("listed_dirs");
  json.integer(d.listed_dirs);
  json.key("denied_dirs");
  json.integer(d.denied_dirs);
  if (options.reader == ScanReader::mft) write_listings(json, d);
  json.key("system_slept");
  json.boolean(elapsed.slept());
  if (peak) {
    json.key("peak_memory_bytes");
    json.integer(*peak);
  }
  json.key("error_count");
  json.integer(result.errors.size());
  json.key("root");
  json.begin_object();
  json.key("files");
  json.integer(root.files);
  json.key("dirs");
  json.integer(root.dirs);
  json.key("allocated");
  json.integer(root.allocated);
  json.key("logical");
  json.integer(root.logical);
  json.end_object();
  json.end_object();
  return json.text();
}

}  // namespace maior::cli
