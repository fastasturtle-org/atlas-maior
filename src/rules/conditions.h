#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "tree/tree.h"

namespace maior::rules {

// What a check sees of a place that its name or path made a candidate.
struct Place {
  const tree::Tree& tree;
  tree::NodeRef node;
  tree::NodeRef parent;  // kNoNode for the root
};

// A condition tested only on candidates, so it may scan children.
class Check {
 public:
  virtual ~Check() = default;
  [[nodiscard]] virtual bool holds(const Place& place) const = 0;
};

// How a condition becomes part of a compiled rule. A fact about ancestors is carried down the
// walk, so it costs nothing per candidate.
class RuleBuilder {
 public:
  virtual ~RuleBuilder() = default;
  virtual void add_check(std::unique_ptr<Check> check) = 0;
  // One ancestor holds a child with each of these exact names.
  virtual void ancestor_has(std::span<const std::string> names) = 0;
  // An ancestor has one of these exact names; with `absent`, no ancestor has one.
  virtual void ancestor_name(std::span<const std::string> names, bool absent = false) = 0;
  // An ancestor matches this path pattern.
  virtual void ancestor_path(std::string_view pattern) = 0;
  // Exact names of children: a rule without a name or a path finds its places by them.
  virtual void child_names(std::span<const std::string> names) = 0;
};

// child_paths: "<child>/<name>", two exact names.
enum class Values { names, globs, path, child_paths };

// A new kind of condition is a function and one entry of the table in conditions.cpp.
struct ConditionKind {
  std::string_view key;
  Values values;
  bool single;  // one string, not a list
  void (*compile)(std::span<const std::string> values, RuleBuilder& builder);
};

[[nodiscard]] std::span<const ConditionKind> condition_kinds();
[[nodiscard]] const ConditionKind* find_condition(std::string_view key);
// Why the values do not fit the kind; nullopt if they do.
[[nodiscard]] std::optional<std::string> check_values(const ConditionKind& kind,
                                                      std::span<const std::string> values);

}  // namespace maior::rules
