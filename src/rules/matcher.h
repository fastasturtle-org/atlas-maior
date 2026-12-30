#pragma once

#include <memory>
#include <stop_token>

#include "rules/index.h"
#include "rules/rule_set.h"
#include "tree/tree.h"

namespace maior::rules {

// The best rule for each matched node. Returns nullptr when stopped.
[[nodiscard]] std::shared_ptr<const Index> match(const tree::Tree& tree,
                                                 std::shared_ptr<const RuleSet> rules,
                                                 std::stop_token stop = {});

}  // namespace maior::rules
