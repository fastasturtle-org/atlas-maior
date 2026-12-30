#pragma once

#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>

#include "rules/index.h"
#include "rules/model.h"
#include "rules/rule_set.h"
#include "tree/tree.h"

namespace maior::test {

// Entries below the root: "a/b/" is a folder, "a/f" a file of 10 bytes, "a/f=300" one of 300.
// Folders on the way are made as needed.
[[nodiscard]] tree::Tree rule_tree(std::string_view root,
                                   std::initializer_list<std::string_view> entries);
// The node at a path below the root ("" is the root); kNoNode if missing.
[[nodiscard]] tree::NodeRef at(const tree::Tree& tree, std::string_view below);

// One user group from TOML text, compiled; REQUIREs no load error.
[[nodiscard]] std::shared_ptr<const rules::RuleSet> user_rules(
    std::string_view toml, std::string_view home = "/home/me",
    const rules::Settings& settings = {});
// The built-in groups, compiled.
[[nodiscard]] std::shared_ptr<const rules::RuleSet> builtin_rules(
    std::string_view home = "/home/me", const rules::Settings& settings = {});

// The full id of the rule of the place, "" if none.
[[nodiscard]] std::string rule_of(const rules::Index& index, const tree::Tree& tree,
                                  std::string_view below);

}  // namespace maior::test
