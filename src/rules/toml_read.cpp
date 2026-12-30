#include "rules/toml_read.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <set>
#include <string>

#define TOML_ENABLE_FORMATTERS 0
#include <toml.hpp>

#include "rules/conditions.h"
#include "rules/pattern.h"
#include "rules/template.h"
#include "util/utf8.h"

namespace maior::rules {
namespace {

constexpr std::size_t kMaxText = 4000;
constexpr std::size_t kMaxRules = 1000;
constexpr std::size_t kMaxValues = 100;
// Checked before the parser: it builds the tables of a dotted key or a table header without
// its depth limit, then walks and frees them recursively, so a deep key ends the stack.
constexpr std::size_t kMaxFile = 1024 * 1024;
constexpr std::size_t kMaxLine = 4096;
constexpr std::size_t kMaxKeyParts = 16;
constexpr std::size_t kMaxTables = 2000;

// Thrown inside this file only; each parse function turns it into a LoadError.
struct Failure {
  std::uint32_t line = 0;
  std::uint32_t column = 0;
  std::string key;
  std::string message;
};

[[noreturn]] void fail(const toml::node* node, std::string_view key, std::string message) {
  Failure failure{.key = std::string(key), .message = std::move(message)};
  if (node != nullptr) {
    failure.line = node->source().begin.line;
    failure.column = node->source().begin.column;
  }
  throw failure;
}

// A text for the page: a control character becomes a space, a deceptive one goes, and runs of
// spaces become one.
std::string plain_text(std::string_view text) {
  std::string out;
  for (std::size_t i = 0; i < text.size();) {
    char32_t code = 0;
    const std::size_t length = decode_utf8(text, i, code);
    if (control_char(code)) {
      out += ' ';
    } else if (!deceptive_char(code)) {
      out.append(text.substr(i, length));
    }
    i += length;
  }
  std::string squeezed;
  for (const char c : out) {
    if (c != ' ' || (!squeezed.empty() && squeezed.back() != ' ')) squeezed += c;
  }
  while (squeezed.ends_with(' ')) squeezed.pop_back();
  return squeezed;
}

class Fields {
 public:
  // A key that `known` refuses fails here, before a missing key: a typo of a required key names
  // the typo.
  Fields(const toml::table& table, std::string_view where, bool (*known)(std::string_view key))
      : table_(table), where_(where) {
    const toml::node* first = nullptr;
    std::string_view first_key;
    for (const auto& [key, node] : table_) {
      if (known(key.str())) continue;
      const auto at = [](const toml::node* n) {
        return std::pair(n->source().begin.line, n->source().begin.column);
      };
      if (first == nullptr || at(&node) < at(first)) {
        first = &node;
        first_key = key.str();
      }
    }
    if (first != nullptr) fail_unknown(first, first_key);
  }

  // Every key that the table has must have been read; call last.
  void done() const {
    for (const auto& [key, node] : table_) {
      if (!read_.contains(std::string(key.str()))) fail_unknown(&node, key.str());
    }
  }

  const toml::node* get(std::string_view key) {
    read_.emplace(key);
    return table_.get(key);
  }

  std::string text(std::string_view key, bool required) {
    const toml::node* node = get(key);
    if (node == nullptr) {
      if (required) fail_here(key, std::format("{} needs '{}'", where_, key));
      return {};
    }
    const auto* value = node->as_string();
    if (value == nullptr) fail(node, key, std::format("'{}' must be a string", key));
    if (value->get().size() > kMaxText) fail(node, key, std::format("'{}' is too long", key));
    return value->get();
  }

  bool flag(std::string_view key) {
    const toml::node* node = get(key);
    if (node == nullptr) return false;
    const auto* value = node->as_boolean();
    if (value == nullptr) fail(node, key, std::format("'{}' must be true or false", key));
    return value->get();
  }

  // A string or an array of strings.
  std::vector<std::string> list(std::string_view key, bool may_be_empty = false) {
    const toml::node* node = get(key);
    if (node == nullptr) return {};
    if (const auto* one = node->as_string()) return {one->get()};
    const auto* array = node->as_array();
    if (array == nullptr) fail(node, key, std::format("'{}' must be a string or a list", key));
    if (array->empty() && !may_be_empty) {
      fail(node, key, std::format("'{}' must not be empty", key));
    }
    if (array->size() > kMaxValues) fail(node, key, std::format("'{}' is too long", key));
    std::vector<std::string> values;
    for (const toml::node& item : *array) {
      const auto* value = item.as_string();
      if (value == nullptr) fail(&item, key, std::format("'{}' must hold strings", key));
      values.push_back(value->get());
    }
    return values;
  }

  [[noreturn]] void fail_here(std::string_view key, std::string message) const {
    fail(&table_, key, std::move(message));
  }

  [[noreturn]] void fail_unknown(const toml::node* node, std::string_view key) const {
    fail(node, key, std::format("unknown key '{}' in {}", key, where_));
  }

  [[nodiscard]] const toml::table& table() const { return table_; }

 private:
  const toml::table& table_;
  std::string where_;
  std::set<std::string, std::less<>> read_;
};

const toml::table& table_at(const toml::node* node, std::string_view key) {
  const auto* table = node == nullptr ? nullptr : node->as_table();
  if (table == nullptr) fail(node, key, std::format("'{}' must be a table", key));
  return *table;
}

Kind kind_of(Fields& fields) {
  const toml::node* node = fields.get("kind");
  const std::string kind = fields.text("kind", false);
  if (kind.empty()) return Kind::any;
  if (kind == "file") return Kind::file;
  if (kind == "folder") return Kind::folder;
  fail(node, "kind", "'kind' must be \"file\" or \"folder\"");
}

void check_names(const toml::node* node, std::string_view key,
                 const std::vector<std::string>& names) {
  for (const std::string& name : names) {
    if (name.empty() || name.find('/') != std::string::npos) {
      fail(node, key, std::format("'{}' must hold names without '/'", key));
    }
  }
}

template <std::size_t N>
bool one_of(const std::array<std::string_view, N>& keys, std::string_view key) {
  return std::ranges::contains(keys, key);
}

bool group_key(std::string_view key) {
  static constexpr std::array<std::string_view, 4> kKeys{"id", "title", "description", "draft"};
  return one_of(kKeys, key);
}

bool rule_key(std::string_view key) {
  static constexpr std::array<std::string_view, 10> kKeys{
      "id",   "title", "title_from", "explain", "home_child",
      "kind", "label", "name",       "path",    "entity"};
  return one_of(kKeys, key) || find_condition(key) != nullptr;
}

bool valid_name_of_part(std::string_view name) {
  return !name.empty() && name.size() <= 32 && name[0] >= 'a' && name[0] <= 'z' &&
         std::ranges::all_of(name, [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
         });
}

bool entity_key(std::string_view key) {
  static constexpr std::array<std::string_view, 10> kKeys{"name", "fallback", "gone_name", "split",
                                                          "key",  "family",   "unit",      "probe",
                                                          "file", "json_key"};
  return one_of(kKeys, key);
}

bool file_key(std::string_view key) { return key == "group" || key == "rule" || key == "lookup"; }

// A template whose placeholders are all in `known`.
void check_template(Fields& fields, std::string_view key, const std::string& text,
                    const std::vector<std::string>& known) {
  if (text.empty()) return;
  const auto pieces = parse_template(text);
  if (!pieces) fail(fields.get(key), key, std::format("'{}' {}", key, pieces.error()));
  for (const TemplatePiece& piece : *pieces) {
    if (piece.placeholder && !std::ranges::contains(known, piece.text)) {
      fail(fields.get(key), key,
           std::format("'{}' has the placeholder '{{{}}}', which this rule cannot fill", key,
                       piece.text));
    }
  }
}

bool plain_name(std::string_view name) {
  return !name.empty() && name != "." && name != ".." && name.size() <= 255 &&
         name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos &&
         name.find('\0') == std::string_view::npos;
}

Entity read_entity_table(const toml::table& table) {
  Fields fields(table, "'entity'", entity_key);
  Entity entity;
  entity.name = plain_text(fields.text("name", false));
  entity.fallback = plain_text(fields.text("fallback", false));
  entity.gone_name = plain_text(fields.text("gone_name", false));
  entity.split = fields.text("split", false);
  entity.key = fields.text("key", false);
  entity.family = plain_text(fields.text("family", false));
  entity.unit = plain_text(fields.text("unit", false));
  entity.file = fields.text("file", false);
  entity.json_key = fields.text("json_key", false);
  if (const toml::node* node = fields.get("probe")) {
    const std::string name = fields.text("probe", false);
    const auto probe = parse_probe(name);
    if (!probe) {
      fail(node, "probe", std::format("'probe' must be line-file or json-key, not \"{}\"", name));
    }
    entity.probe = *probe;
  }
  std::vector<std::string> known{"folder", "parent"};
  check_template(fields, "fallback", entity.fallback, known);
  if (!entity.split.empty()) {
    const auto pieces = parse_split(entity.split);
    if (!pieces) fail(fields.get("split"), "split", std::format("'split' {}", pieces.error()));
    for (const SplitPiece& piece : *pieces) {
      if (piece.part) known.push_back(piece.text);
    }
  }
  if (entity.probe != Probe::none) known.emplace_back("probe");
  for (const std::string_view key : {"name", "gone_name", "key", "family"}) {
    const std::string& text = key == "name"        ? entity.name
                              : key == "gone_name" ? entity.gone_name
                              : key == "key"       ? entity.key
                                                   : entity.family;
    check_template(fields, key, text, known);
  }
  if (entity.probe == Probe::none) {
    for (const std::string_view key : {"file", "json_key", "gone_name"}) {
      if (table.contains(key)) {
        fail(fields.get(key), key, std::format("'{}' needs a 'probe'", key));
      }
    }
  } else {
    if (!plain_name(entity.file)) {
      fail(table.contains("file") ? fields.get("file") : nullptr, "file",
           "'file' must be one plain name inside the place, without '/'");
    }
    if ((entity.probe == Probe::json_key) == entity.json_key.empty()) {
      fail(fields.get("json_key"), "json_key",
           entity.probe == Probe::json_key ? "the probe json-key needs 'json_key'"
                                           : "'json_key' is only for the probe json-key");
    }
  }
  if (!entity.unit.empty() && entity.family.empty()) {
    fail(fields.get("unit"), "unit", "'unit' needs a 'family'");
  }
  fields.done();
  return entity;
}

std::optional<Entity> read_entity(Fields& fields) {
  const toml::node* node = fields.get("entity");
  if (node == nullptr) return std::nullopt;
  if (const auto* flag = node->as_boolean()) {
    return flag->get() ? std::optional<Entity>(Entity{}) : std::nullopt;
  }
  const auto* table = node->as_table();
  if (table == nullptr) fail(node, "entity", "'entity' must be true, false or a table");
  return read_entity_table(*table);
}

Lookup read_lookup(Fields& top) {
  Lookup lookup;
  const toml::node* node = top.get("lookup");
  if (node == nullptr) return lookup;
  for (const auto& [part, table] : table_at(node, "lookup")) {
    if (!valid_name_of_part(part.str())) {
      fail(&table, part.str(), "a lookup table needs a name of lower-case letters, digits and '_'");
    }
    auto& words = lookup[std::string(part.str())];
    for (const auto& [value, text] : table_at(&table, part.str())) {
      const auto* string = text.as_string();
      if (string == nullptr) fail(&text, value.str(), "a lookup entry must be a string");
      if (string->get().size() > kMaxText) fail(&text, value.str(), "a lookup entry is too long");
      words.emplace(std::string(value.str()), plain_text(string->get()));
    }
  }
  return lookup;
}

// A lookup table that no `split` of the file fills is a typo of its name.
void check_lookup_used(Fields& top, const Group& group) {
  std::set<std::string, std::less<>> parts;
  for (const Rule& rule : group.rules) {
    if (!rule.entity || rule.entity->split.empty()) continue;
    for (const SplitPiece& piece :
         parse_split(rule.entity->split).value_or(std::vector<SplitPiece>{})) {
      if (piece.part) parts.insert(piece.text);
    }
  }
  for (const auto& [name, words] : group.lookup) {
    if (parts.contains(name)) continue;
    const toml::node* table = top.get("lookup");
    const toml::node* entry =
        table != nullptr && table->as_table() != nullptr ? table->as_table()->get(name) : nullptr;
    fail(entry, name, std::format("no 'split' of this file has the part '{{{}}}'", name));
  }
}

bool rules_file_key(std::string_view key) { return key == "rule"; }

bool settings_key(std::string_view key) { return key == "off" || key == "cache"; }

Rule read_rule(const toml::table& table) {
  Fields fields(table, "a rule", rule_key);
  Rule rule;
  rule.id = fields.text("id", true);
  const std::string where = std::format("rule '{}'", rule.id);
  if (!valid_id(rule.id)) {
    fail(fields.get("id"), "id", "a rule id must be lower-case letters, digits and '-'");
  }
  rule.title = plain_text(fields.text("title", false));
  rule.untitled = rule.title.empty();
  rule.title_from = fields.text("title_from", false);
  if (rule.untitled && rule.title_from.empty()) {
    fields.fail_here("title", std::format("{} needs 'title', or 'title_from' with the id of a rule "
                                          "of this file that has a title",
                                          where));
  }
  if (!rule.untitled && !rule.title_from.empty()) {
    fail(fields.get("title_from"), "title_from",
         std::format("{} has a title, so it cannot have 'title_from'", where));
  }
  rule.explain = plain_text(fields.text("explain", true));
  rule.home_child = fields.flag("home_child");
  rule.kind = kind_of(fields);
  if (const toml::node* node = fields.get("label")) {
    const std::string label = fields.text("label", false);
    const auto parsed_label = parse_label(label);
    if (!parsed_label) {
      fail(node, "label",
           std::format("'label' must be auto, name, title or both, not \"{}\"", label));
    }
    rule.label = *parsed_label;
  }
  rule.entity = read_entity(fields);
  if (rule.entity && table.contains("label")) {
    fail(fields.get("label"), "label", "a rule with 'entity' shows its name; it has no 'label'");
  }
  if (rule.untitled && rule.entity && rule.entity->name.empty()) {
    fail(fields.get("entity"), "entity",
         std::format("{} has no title, so its 'entity' needs a 'name'", where));
  }
  rule.names = fields.list("name");
  check_names(fields.get("name"), "name", rule.names);
  rule.paths = fields.list("path");
  for (const std::string& path : rule.paths) {
    if (const auto checked = check_path(path); !checked) {
      fail(fields.get("path"), "path", std::format("'path': {}", checked.error()));
    }
  }
  for (const ConditionKind& kind : condition_kinds()) {
    const toml::node* node = fields.get(kind.key);
    if (node == nullptr) continue;
    if (kind.single && node->as_string() == nullptr) {
      fail(node, kind.key, std::format("'{}' must be a string", kind.key));
    }
    Condition condition{.key = std::string(kind.key), .values = fields.list(kind.key)};
    if (auto problem = check_values(kind, condition.values)) {
      fail(node, kind.key, std::format("'{}': {}", kind.key, *problem));
    }
    rule.conditions.push_back(std::move(condition));
  }
  const bool anchored = std::ranges::any_of(rule.conditions, [](const Condition& c) {
    return c.key == "inside" &&
           std::ranges::any_of(c.values, [](const std::string& v) { return !has_wildcard(v); });
  });
  if (rule.names.empty() && rule.paths.empty() && !anchored) {
    fields.fail_here("name",
                     std::format("{} needs 'name', 'path' or an exact name in 'inside'", where));
  }
  if (rule.untitled) {
    if (rule.label == Label::title || rule.label == Label::both) {
      fail(fields.get("label"), "label",
           std::format("{} has no title, so 'label' must be auto or name", where));
    }
  }
  fields.done();
  return rule;
}

std::vector<Rule> read_rules(Fields& top) {
  std::vector<Rule> rules;
  const toml::node* node = top.get("rule");
  if (node == nullptr) return rules;
  const auto* array = node->as_array();
  if (array == nullptr || !array->is_array_of_tables()) {
    fail(node, "rule", "'rule' must be written as [[rule]] tables");
  }
  if (array->size() > kMaxRules) fail(node, "rule", "too many rules in one file");
  std::set<std::string, std::less<>> ids;
  for (const toml::node& item : *array) {
    Rule rule = read_rule(*item.as_table());
    if (!ids.insert(rule.id).second) {
      fail(&item, "id", std::format("the rule id '{}' is used twice", rule.id));
    }
    rules.push_back(std::move(rule));
  }
  // An untitled rule takes the title of a titled rule of the same file for lists of rules.
  for (std::size_t i = 0; i < rules.size(); ++i) {
    Rule& rule = rules[i];
    if (!rule.untitled) continue;
    const auto from = std::ranges::find(rules, rule.title_from, &Rule::id);
    if (from == rules.end() || from->untitled) {
      fail((*array)[i].as_table()->get("title_from"), "title_from",
           std::format("'title_from' of rule '{}' must name a rule of this file with a title, not "
                       "\"{}\"",
                       rule.id, rule.title_from));
    }
    rule.title = from->title;
  }
  return rules;
}

LoadError error_of(std::string_view file, Failure failure) {
  return LoadError{.file = std::string(file),
                   .line = failure.line,
                   .column = failure.column,
                   .key = std::move(failure.key),
                   .message = std::move(failure.message)};
}

bool bare_key_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
         c == '-';
}

// Long lines, keys of many parts and too many [[tables]], found without a parser: strings and
// comments are skipped, and the dots of one run of key parts are counted.
std::optional<Failure> too_large(std::string_view text) {
  if (text.size() > kMaxFile) return Failure{.message = "the file is larger than 1 MB"};
  enum class In { code, basic, literal, multi_basic, multi_literal, comment };
  In in = In::code;
  std::uint32_t line = 1;
  std::size_t line_start = 0;
  std::size_t dots = 0;
  std::size_t tables = 0;
  bool line_empty = true;
  const auto failure = [&](std::string message) {
    return Failure{.line = line, .column = 1, .message = std::move(message)};
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\n') {
      if (i - line_start > kMaxLine) return failure("a line is longer than 4 KB");
      ++line;
      line_start = i + 1;
      line_empty = true;
      dots = 0;
      if (in == In::comment || in == In::basic || in == In::literal) in = In::code;
      continue;
    }
    const std::string_view rest = text.substr(i);
    switch (in) {
      case In::comment:
        continue;
      case In::basic:
      case In::multi_basic:
        if (c == '\\') {
          if (i + 1 < text.size() && text[i + 1] != '\n') ++i;
        } else if (in == In::basic && c == '"') {
          in = In::code;
        } else if (in == In::multi_basic && rest.starts_with("\"\"\"")) {
          in = In::code;
          i += 2;
        }
        continue;
      case In::literal:
        if (c == '\'') in = In::code;
        continue;
      case In::multi_literal:
        if (rest.starts_with("'''")) {
          in = In::code;
          i += 2;
        }
        continue;
      case In::code:
        break;
    }
    if (c == '#') {
      in = In::comment;
    } else if (c == '"' || c == '\'') {
      const bool multi = rest.starts_with(c == '"' ? "\"\"\"" : "'''");
      in = c == '"' ? (multi ? In::multi_basic : In::basic)
                    : (multi ? In::multi_literal : In::literal);
      if (multi) i += 2;
    } else if (c == '.') {
      if (++dots >= kMaxKeyParts) return failure("a key has more than 16 parts");
    } else if (!bare_key_char(c) && c != ' ' && c != '\t' && c != '\r') {
      dots = 0;
      if (c == '[' && line_empty && rest.starts_with("[[") && ++tables > kMaxTables) {
        return failure("more than 2,000 rules in one file");
      }
    }
    if (c != ' ' && c != '\t') line_empty = false;
  }
  if (text.size() - line_start > kMaxLine) return failure("a line is longer than 4 KB");
  return std::nullopt;
}

template <class Read>
auto parse(std::string_view text, std::string_view file, Read read)
    -> std::expected<decltype(read(std::declval<const toml::table&>())), LoadError> {
  if (auto failure = too_large(text)) return std::unexpected(error_of(file, std::move(*failure)));
  try {
    const toml::table root = toml::parse(text, file);
    return read(root);
  } catch (const toml::parse_error& error) {
    return std::unexpected(LoadError{.file = std::string(file),
                                     .line = error.source().begin.line,
                                     .column = error.source().begin.column,
                                     .message = std::string(error.description())});
  } catch (Failure& failure) {
    return std::unexpected(error_of(file, std::move(failure)));
  }
}

}  // namespace

std::expected<Group, LoadError> parse_group(std::string_view text, std::string_view file) {
  return parse(text, file, [&](const toml::table& root) {
    Fields top(root, "the file", file_key);
    const toml::node* head = top.get("group");
    if (head == nullptr) top.fail_here("group", "the file needs a [group] table");
    Fields fields(table_at(head, "group"), "[group]", group_key);
    Group group;
    group.id = fields.text("id", true);
    if (!valid_id(group.id)) {
      fail(fields.get("id"), "id", "a group id must be lower-case letters, digits and '-'");
    }
    group.title = plain_text(fields.text("title", true));
    group.description = plain_text(fields.text("description", false));
    group.draft = fields.flag("draft");
    fields.done();
    group.file = std::string(file);
    group.rules = read_rules(top);
    group.lookup = read_lookup(top);
    check_lookup_used(top, group);
    top.done();
    return group;
  });
}

std::expected<std::vector<Rule>, LoadError> parse_rules(std::string_view text,
                                                        std::string_view file) {
  return parse(text, file, [&](const toml::table& root) {
    Fields top(root, "the file", rules_file_key);
    std::vector<Rule> rules = read_rules(top);
    top.done();
    return rules;
  });
}

std::expected<Settings, LoadError> parse_settings(std::string_view text, std::string_view file) {
  return parse(text, file, [&](const toml::table& root) {
    Fields top(root, "the settings", settings_key);
    Settings settings;
    if (const auto* node = top.get("cache")) {
      const auto& table = table_at(node, "cache");
      Fields cache(table, "cache", [](std::string_view key) { return key == "last_scan"; });
      if (table.contains("last_scan")) settings.last_scan = cache.flag("last_scan");
      cache.done();
    }
    settings.off = top.list("off", true);
    top.done();
    return settings;
  });
}

}  // namespace maior::rules
