#include "rules/conditions.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>
#include <vector>

#include "rules/pattern.h"

namespace maior::rules {
namespace {

using tree::NodeRef;

bool has_child(const tree::Tree& tree, NodeRef dir, std::string_view pattern, NodeRef except) {
  const bool exact = !has_wildcard(pattern);
  for (const NodeRef child : tree.children(dir)) {
    if (child == except) continue;
    const std::string_view name = tree.name(child);
    if (exact ? name == pattern : glob_match(pattern, name)) return true;
  }
  return false;
}

class Inside final : public Check {
 public:
  explicit Inside(std::span<const std::string> names) : names_(names.begin(), names.end()) {}

  bool holds(const Place& place) const override {
    if (!place.tree.is_dir(place.node)) return false;
    return std::ranges::all_of(names_, [&](const std::string& name) {
      return has_child(place.tree, place.node, name, tree::kNoNode);
    });
  }

 private:
  std::vector<std::string> names_;
};

class NextTo final : public Check {
 public:
  explicit NextTo(std::span<const std::string> names) : names_(names.begin(), names.end()) {}

  bool holds(const Place& place) const override {
    if (place.parent == tree::kNoNode) return false;
    return std::ranges::all_of(names_, [&](const std::string& name) {
      return has_child(place.tree, place.parent, name, place.node);
    });
  }

 private:
  std::vector<std::string> names_;
};

// For each "<child>/<name>": the place has the child, and the child is a file or a folder that
// holds <name>. Reads the children of the child only when it is a folder.
class FolderHolds final : public Check {
 public:
  explicit FolderHolds(std::span<const std::string> values) {
    for (const std::string& value : values) {
      const std::size_t slash = value.find('/');
      pairs_.emplace_back(value.substr(0, slash), value.substr(slash + 1));
    }
  }

  bool holds(const Place& place) const override {
    if (!place.tree.is_dir(place.node)) return false;
    return std::ranges::all_of(pairs_, [&](const auto& pair) {
      for (const NodeRef child : place.tree.children(place.node)) {
        if (place.tree.name(child) != pair.first) continue;
        return !place.tree.is_dir(child) ||
               has_child(place.tree, child, pair.second, tree::kNoNode);
      }
      return false;
    });
  }

 private:
  std::vector<std::pair<std::string, std::string>> pairs_;
};

// The opposite of another check: none of the names is there.
class NoneOf final : public Check {
 public:
  NoneOf(std::span<const std::string> names, bool siblings)
      : names_(names.begin(), names.end()), siblings_(siblings) {}

  bool holds(const Place& place) const override {
    const NodeRef dir = siblings_ ? place.parent : place.node;
    if (dir == tree::kNoNode || !place.tree.is_dir(dir)) return true;
    return std::ranges::none_of(names_, [&](const std::string& name) {
      return has_child(place.tree, dir, name, siblings_ ? place.node : tree::kNoNode);
    });
  }

 private:
  std::vector<std::string> names_;
  bool siblings_;
};

constexpr std::array kKinds{
    ConditionKind{.key = "inside",
                  .values = Values::globs,
                  .single = false,
                  .compile =
                      [](std::span<const std::string> values, RuleBuilder& builder) {
                        builder.add_check(std::make_unique<Inside>(values));
                        builder.child_names(values);
                      }},
    ConditionKind{.key = "next_to",
                  .values = Values::globs,
                  .single = false,
                  .compile =
                      [](std::span<const std::string> values, RuleBuilder& builder) {
                        builder.add_check(std::make_unique<NextTo>(values));
                      }},
    ConditionKind{.key = "not_inside",
                  .values = Values::globs,
                  .single = false,
                  .compile =
                      [](std::span<const std::string> values, RuleBuilder& builder) {
                        builder.add_check(std::make_unique<NoneOf>(values, false));
                      }},
    ConditionKind{.key = "not_next_to",
                  .values = Values::globs,
                  .single = false,
                  .compile =
                      [](std::span<const std::string> values, RuleBuilder& builder) {
                        builder.add_check(std::make_unique<NoneOf>(values, true));
                      }},
    ConditionKind{.key = "folder_holds",
                  .values = Values::child_paths,
                  .single = false,
                  .compile =
                      [](std::span<const std::string> values, RuleBuilder& builder) {
                        builder.add_check(std::make_unique<FolderHolds>(values));
                      }},
    ConditionKind{.key = "ancestor_has",
                  .values = Values::names,
                  .single = false,
                  .compile = [](std::span<const std::string> values,
                                RuleBuilder& builder) { builder.ancestor_has(values); }},
    ConditionKind{.key = "ancestor_name",
                  .values = Values::names,
                  .single = false,
                  .compile = [](std::span<const std::string> values,
                                RuleBuilder& builder) { builder.ancestor_name(values); }},
    ConditionKind{.key = "not_ancestor_name",
                  .values = Values::names,
                  .single = false,
                  .compile = [](std::span<const std::string> values,
                                RuleBuilder& builder) { builder.ancestor_name(values, true); }},
    ConditionKind{.key = "ancestor_path",
                  .values = Values::path,
                  .single = true,
                  .compile = [](std::span<const std::string> values,
                                RuleBuilder& builder) { builder.ancestor_path(values.front()); }},
};

std::optional<std::string> check_name(std::string_view name, bool globs) {
  if (name.empty()) return "a name must not be empty";
  if (name.find('/') != std::string_view::npos) return "a name must not have '/'";
  if (!globs && has_wildcard(name)) return "this key takes exact names, no '*' or '?'";
  return std::nullopt;
}

// "<child>/<name>": two exact names, neither "." nor "..".
std::optional<std::string> check_child_path(std::string_view value) {
  const std::size_t slash = value.find('/');
  if (slash == std::string_view::npos) return "a value must be '<child>/<name>'";
  for (const std::string_view part : {value.substr(0, slash), value.substr(slash + 1)}) {
    if (auto problem = check_name(part, false)) return problem;
    if (part == "." || part == "..") return "a name must not be '.' or '..'";
  }
  return std::nullopt;
}

}  // namespace

std::span<const ConditionKind> condition_kinds() { return kKinds; }

const ConditionKind* find_condition(std::string_view key) {
  const auto found = std::ranges::find(kKinds, key, &ConditionKind::key);
  return found == kKinds.end() ? nullptr : &*found;
}

std::optional<std::string> check_values(const ConditionKind& kind,
                                        std::span<const std::string> values) {
  if (values.empty()) return "the list must not be empty";
  for (const std::string& value : values) {
    if (kind.values == Values::path) {
      if (const auto checked = check_path(value); !checked) return checked.error();
    } else if (kind.values == Values::child_paths) {
      if (auto problem = check_child_path(value)) return std::format("{}: '{}'", *problem, value);
    } else if (auto problem = check_name(value, kind.values == Values::globs)) {
      return std::format("{}: '{}'", *problem, value);
    }
  }
  return std::nullopt;
}

}  // namespace maior::rules
