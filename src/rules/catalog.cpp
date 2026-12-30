#include "rules/catalog.h"

#include <algorithm>
#include <format>
#include <set>

#include "rules/toml_read.h"

namespace maior::rules {
namespace {

// "a.b.toml" → "a"; "a.toml" → "a" with no part.
struct BuiltinName {
  std::string group;
  bool part = false;
};

BuiltinName builtin_name(std::string_view file) {
  std::string_view stem = file.substr(0, file.rfind(".toml"));
  const std::size_t dot = stem.find('.');
  return BuiltinName{.group = std::string(stem.substr(0, dot)), .part = dot != std::string::npos};
}

Group* find_group(std::vector<Group>& groups, std::string_view id) {
  const auto found = std::ranges::find(groups, id, &Group::id);
  return found == groups.end() ? nullptr : &*found;
}

}  // namespace

Catalog load_catalog(std::span<const SourceFile> builtin, std::span<const SourceFile> user) {
  Catalog catalog;
  for (const SourceFile& file : builtin) {
    const BuiltinName name = builtin_name(file.name);
    if (!name.part) {
      auto group = parse_group(file.text, file.name);
      if (!group) {
        catalog.errors.push_back(std::move(group.error()));
        continue;
      }
      group->builtin = true;
      catalog.groups.push_back(std::move(*group));
      continue;
    }
    auto rules = parse_rules(file.text, file.name);
    Group* group = find_group(catalog.groups, name.group);
    if (!rules || group == nullptr) {
      catalog.errors.push_back(
          rules ? LoadError{.file = file.name,
                            .message = std::format("no built-in group '{}'", name.group)}
                : std::move(rules.error()));
      continue;
    }
    for (Rule& rule : *rules) {
      if (std::ranges::contains(group->rules, rule.id, &Rule::id)) {
        catalog.errors.push_back(LoadError{
            .file = file.name, .key = "id", .message = std::format("rule '{}' twice", rule.id)});
        continue;
      }
      group->rules.push_back(std::move(rule));
    }
  }

  std::vector<const SourceFile*> sorted;
  for (const SourceFile& file : user) sorted.push_back(&file);
  std::ranges::sort(sorted, {}, &SourceFile::name);
  std::set<std::string, std::less<>> user_ids;
  for (const SourceFile* file : sorted) {
    auto group = parse_group(file->text, file->name);
    if (!group) {
      catalog.errors.push_back(std::move(group.error()));
      continue;
    }
    if (!user_ids.insert(group->id).second) {
      catalog.errors.push_back(LoadError{
          .file = file->name,
          .key = "id",
          .message =
              std::format("group '{}' is in another file too; this file is skipped", group->id)});
      continue;
    }
    group->replaces_builtin = std::erase_if(catalog.groups, [&](const Group& g) {
                                return g.builtin && g.id == group->id;
                              }) > 0;
    catalog.groups.push_back(std::move(*group));
  }
  return catalog;
}

}  // namespace maior::rules
