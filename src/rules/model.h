#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace maior::rules {

enum class Kind : std::uint8_t { any, file, folder };

// What the tab of a place shows: the page decides `automatic` by the folder name.
enum class Label : std::uint8_t { automatic, name, title, both };

[[nodiscard]] std::string_view label_name(Label label);
[[nodiscard]] std::optional<Label> parse_label(std::string_view name);

// A probe reads one small file of a named place to name it (see entity.h).
enum class Probe : std::uint8_t { none, line_file, json_key };

[[nodiscard]] std::string_view probe_name(Probe probe);
[[nodiscard]] std::optional<Probe> parse_probe(std::string_view name);

// A rule with this makes named places. The texts are templates with {placeholders}; empty means
// the default: the rule title for `name`, "{folder}" for `fallback`, the place itself for `key`.
struct Entity {
  std::string name;
  std::string fallback;
  std::string gone_name;  // when the path that the probe read does not exist
  std::string split;      // parts of the folder name: "{product:letters}{version:version?}"
  std::string key;
  std::string family;
  std::string unit;
  Probe probe = Probe::none;
  std::string file;  // one plain name inside the place
  std::string json_key;
};

// A condition of a kind in the table of conditions.h; values are names, globs or path patterns.
struct Condition {
  std::string key;
  std::vector<std::string> values;
};

struct Rule {
  std::string id;
  std::string title;
  std::string explain;
  Kind kind = Kind::any;
  Label label = Label::automatic;
  std::vector<std::string> names;  // any of them, anywhere in the tree
  std::vector<std::string> paths;  // any of them
  std::vector<Condition> conditions;
  // With `next_to` or `inside`, the rule takes a folder right in the home folder only with this
  // set: a stray marker in the home folder could otherwise produce a false match.
  bool home_child = false;
  // No title in the file: the page names each place by its folder name. `title` then holds the
  // title of the rule `title_from` of the same file, for lists of rules.
  bool untitled = false;
  std::string title_from;
  std::optional<Entity> entity;
};

// [lookup.<part>] of a group file: the text that replaces a value of a part of `split`.
using Lookup = std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>>;

struct Group {
  std::string id;
  std::string title;
  std::string description;
  bool draft = false;
  bool builtin = false;
  bool replaces_builtin = false;  // a user group with the id of a built-in one
  std::string file;               // the file name, for the listing
  std::vector<Rule> rules;
  Lookup lookup;
};

struct LoadError {
  std::string file;
  std::uint32_t line = 0;  // 0: unknown
  std::uint32_t column = 0;
  std::string key;  // the key at fault, when known
  std::string message;
};

struct Settings {
  bool last_scan = true;
  std::vector<std::string> off;  // full rule ids
};

[[nodiscard]] std::string full_id(std::string_view group, std::string_view rule);
// Lower-case letters, digits and '-', not empty.
[[nodiscard]] bool valid_id(std::string_view id);

}  // namespace maior::rules
