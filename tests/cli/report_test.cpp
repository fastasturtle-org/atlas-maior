#include "cli/report.h"

#include <catch2/catch_test_macros.hpp>

#include "cli/summary_json.h"
#include "util/json_value.h"

namespace maior::cli {
namespace {

Summary sample() {
  return Summary{
      .path = "/data",
      .elapsed_ms = 12.5,
      .usage = CpuUsage{.user_ms = 1.25, .system_ms = 10.0, .peak_memory_bytes = 3 * 1024 * 1024},
      .root = {.allocated = 4096, .logical = 1000, .files = 2, .dirs = 1},
      .root_own = {.allocated = 0, .logical = 10, .files = 1, .dirs = 1},
      .children = {{.name = "big", .totals = {.allocated = 4096, .logical = 990, .files = 1}}},
      .errors = {{.kind = "read_dir",
                  .path = "/data/x",
                  .message = "Permission denied (os error 13)"}},
  };
}

TEST_CASE("an explicit reader choice reports the actual reader and any fallback") {
  Summary s = sample();
  s.reader = ScanReader::walk;
  s.fallback = "declined";
  auto json = parse_json(format_json(s));
  REQUIRE(json);
  const auto decoded = read_summary(*json);
  REQUIRE(decoded);
  CHECK(decoded->reader == ScanReader::walk);
  CHECK(decoded->fallback == "declined");
  s.reader = ScanReader::mft;
  s.fallback.clear();
  json = parse_json(format_json(s));
  REQUIRE(json);
  REQUIRE(json->find("fallback"));
  CHECK(json->find("fallback")->is_null());
  CHECK(read_summary(*json)->reader == ScanReader::mft);
}

TEST_CASE("the CLI and runner explain apportioned clone sizes") {
  auto s = sample();
  s.shared_clones = true;
  const auto json = parse_json(format_json(s));
  REQUIRE(json);
  const auto decoded = read_summary(*json);
  REQUIRE(decoded);
  CHECK(decoded->shared_clones);
  CHECK(format_text(*decoded).contains("Full APFS clones"));
}

TEST_CASE("human sizes") {
  CHECK(human_size(0) == "0 B");
  CHECK(human_size(1023) == "1023 B");
  CHECK(human_size(1536) == "1.5 KiB");
  CHECK(human_size(3ull * 1024 * 1024 * 1024) == "3.0 GiB");
}

TEST_CASE("text report") {
  CHECK(format_text(sample()) ==
        "/data\n"
        "  size on disk     4.0 KiB  (4096 bytes)\n"
        "  logical size      1000 B  (1000 bytes)\n"
        "  files                  2\n"
        "  directories            1\n"
        "\n"
        "Children (largest size on disk first):\n"
        "     on disk     logical       files      dirs  name\n"
        "     4.0 KiB       990 B           1         0  big/\n"
        "         0 B        10 B           1         0  (files in this directory)\n"
        "\n"
        "Errors: 1\n"
        "  /data/x: Permission denied (os error 13)\n"
        "Elapsed: 0.013 s (CPU: user 0.00 s, system 0.01 s; peak memory 3.0 MiB)\n");
}

TEST_CASE("text report names --cross for each mount point that was not entered") {
  Summary s = sample();
  s.skipped_mounts = {"/data/work", "/data/My Disk"};
  const std::string text = format_text(s);
  CHECK(
      text.contains("Not scanned (other file systems): 2\n"
                    "  /data/work; add --cross /data/work to scan it\n"
                    "  /data/My Disk; add --cross '/data/My Disk' to scan it\n"));
}

TEST_CASE("text report lists the largest files and a sleep") {
  Summary s = sample();
  s.largest_files = std::vector<FileSummary>{{.path = "/data/big/f", .allocated = 4096}};
  s.system_slept = true;
  s.usage.reset();
  const std::string text = format_text(s);
  CHECK(text.contains("\nLargest files:\n     4.0 KiB  /data/big/f\n\nErrors: 1\n"));
  CHECK(
      text.ends_with("Elapsed: 0.013 s\n"
                     "The elapsed time is invalid: the system slept during the scan.\n"));
}

TEST_CASE("JSON report") {
  CHECK(format_json(sample()) ==
        R"json({
  "path": "/data",
  "elapsed_ms": 12.5,
  "usage": {
    "user_ms": 1.25,
    "system_ms": 10.0,
    "peak_memory_bytes": 3145728
  },
  "root": {
    "allocated": 4096,
    "logical": 1000,
    "files": 2,
    "dirs": 1
  },
  "root_own": {
    "allocated": 0,
    "logical": 10,
    "files": 1,
    "dirs": 1
  },
  "children": [
    {
      "name": "big",
      "allocated": 4096,
      "logical": 990,
      "files": 1,
      "dirs": 0
    }
  ],
  "error_count": 1,
  "errors": [
    {
      "kind": "read_dir",
      "path": "/data/x",
      "message": "Permission denied (os error 13)"
    }
  ]
})json");
}

TEST_CASE("JSON report has the optional fields only when set") {
  Summary s = sample();
  s.usage.reset();
  s.errors.clear();
  s.system_slept = true;
  s.largest_files = std::vector<FileSummary>{};
  const std::string json = format_json(s);
  CHECK(json.contains("\"elapsed_ms\": 12.5,\n  \"system_slept\": true,\n  \"root\": {"));
  CHECK(json.contains("\"largest_files\": [],\n  \"error_count\": 0,\n  \"errors\": []\n}"));
}

TEST_CASE("the JSON report reads back to the same summary") {
  Summary full = sample();
  full.system_slept = true;
  full.largest_files = std::vector<FileSummary>{{.path = "/data/big/f", .allocated = 4096}};
  Summary bare = sample();
  bare.usage.reset();
  for (const Summary& s : {full, bare}) {
    const std::string json = format_json(s);
    const auto parsed = parse_json(json);
    REQUIRE(parsed);
    const auto back = read_summary(*parsed);
    REQUIRE(back);
    CHECK(format_json(*back) == json);
  }
}

TEST_CASE("diagnostics keep both scan attempts and never expose individual entries") {
  ScanDiagnostics stages{.approval_ms = 25,
                         .mft_ms = 40,
                         .table_ms = 15,
                         .index_ms = 20,
                         .scope_ms = 5,
                         .walk_ms = 60,
                         .indexed_dirs = 3,
                         .listed_dirs = 5,
                         .denied_dirs = 1,
                         .stage = "scope",
                         .layout = "external"};
  const auto alias = listing_bit(ListingReason::dos_alias);
  const auto names = listing_bit(ListingReason::multiple_names);
  const auto time = listing_bit(ListingReason::folder_modified);
  stages.listings.record(alias, 2, 1'250'000);
  stages.listings.record(alias | time, 1, 250'000);
  stages.listings.record(names | alias, 2, 500'000);
  stages.listings.record(names, 0, 100'000);
  stages.listings.record(names, 2, 400'000);
  const ScanOptions options{
      .threads = 3, .reader = ScanReader::mft, .diagnostics = &stages, .no_mft_timeout = true};
  ScanResult result{.fallback = "scope_changed"};
  result.dirs.push_back({.name = Name("private-root"), .total = {.files = 7, .dirs = 9}});
  result.errors.push_back({.path = "private-file"});
  const auto json = format_diagnostics(options, result, {.wall = 0.125, .awake = 0.125}, 10000);
  CHECK_FALSE(json.contains("private"));
  const auto parsed = parse_json(json);
  REQUIRE(parsed);
  JsonFields fields(&*parsed);
  CHECK(fields.text("requested_reader") == "mft");
  CHECK(fields.text("reader") == "walk");
  CHECK(fields.text("fallback") == "scope_changed");
  CHECK(fields.text("stage") == "scope");
  CHECK(fields.text("table_layout") == "external");
  CHECK(fields.boolean("no_mft_timeout"));
  CHECK(fields.count("threads") == 3);
  CHECK(fields.number("elapsed_ms") == 125);
  CHECK(fields.number("approval_ms") == 25);
  CHECK(fields.number("active_ms") == 100);
  CHECK(fields.number("mft_ms") == 40);
  CHECK(fields.number("table_ms") == 15);
  CHECK(fields.number("index_ms") == 20);
  CHECK(fields.number("scope_ms") == 5);
  CHECK(fields.number("walk_ms") == 60);
  CHECK(fields.count("indexed_dirs") == 3);
  CHECK(fields.count("listed_dirs") == 5);
  CHECK(fields.count("denied_dirs") == 1);
  CHECK(fields.count("multiple_reasons") == 2);
  CHECK(fields.count("listing_entries") == 7);
  CHECK(fields.number("listing_ms") == 2.5);
  JsonFields causes(fields.get("listing_reasons"));
  CHECK_FALSE(causes.optional("missing_row"));
  JsonFields aliases(causes.get("dos_alias"));
  CHECK(aliases.count("any") == 3);
  CHECK(aliases.count("only") == 1);
  CHECK(aliases.count("primary") == 2);
  CHECK(aliases.count("entries") == 3);
  CHECK(aliases.number("listing_ms") == 1.5);
  CHECK(aliases.ok());
  JsonFields changed(causes.get("folder_modified"));
  CHECK(changed.count("primary") == 0);
  CHECK(changed.count("any") == 1);
  CHECK(changed.number("listing_ms") == 0);
  CHECK(changed.ok());
  CHECK(causes.ok());
  CHECK_FALSE(fields.boolean("system_slept"));
  CHECK(fields.count("peak_memory_bytes") == 10000);
  CHECK(fields.count("error_count") == 1);
  CHECK(fields.ok());

  result.reader = ScanReader::mft;
  result.fallback.clear();
  stages.approval_ms = 1100;
  stages.walk_ms = 0;
  const auto second = parse_json(format_diagnostics(options, result, {.wall = 1}, std::nullopt));
  REQUIRE(second);
  JsonFields success(&*second);
  CHECK(success.text("reader") == "mft");
  CHECK_FALSE(success.optional("fallback"));
  CHECK_FALSE(success.optional("threads"));
  CHECK_FALSE(success.optional("peak_memory_bytes"));
  CHECK(success.number("active_ms") == 0);
  CHECK(success.boolean("system_slept"));
  CHECK(success.ok());
}

TEST_CASE("walk diagnostics omit the MFT breakdown and an empty index reports no listings") {
  ScanResult result;
  result.dirs.push_back({.name = Name("test")});
  ScanOptions options;
  const auto walk = parse_json(format_diagnostics(options, result, {}, std::nullopt));
  REQUIRE(walk);
  CHECK_FALSE(walk->find("listing_reasons"));
  CHECK_FALSE(walk->find("listing_ms"));
  options.reader = ScanReader::mft;
  result.reader = ScanReader::mft;
  const auto indexed = parse_json(format_diagnostics(options, result, {}, std::nullopt));
  REQUIRE(indexed);
  JsonFields fields(&*indexed);
  JsonFields causes(fields.get("listing_reasons"));
  CHECK(causes.ok());
  CHECK_FALSE(causes.optional("dos_alias"));
  CHECK(fields.count("multiple_reasons") == 0);
  CHECK(fields.number("listing_ms") == 0);
  CHECK(fields.count("listing_entries") == 0);
  CHECK(fields.ok());
}

TEST_CASE("a summary with a missing field is not read") {
  const auto parsed = parse_json(R"({"path": "/x", "elapsed_ms": 1.0})");
  REQUIRE(parsed);
  CHECK_FALSE(read_summary(*parsed));
}

}  // namespace
}  // namespace maior::cli
