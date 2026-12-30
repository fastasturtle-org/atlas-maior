#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "rules/catalog.h"
#include "rules/conditions.h"
#include "rules/model.h"
#include "rules/pattern.h"
#include "scan/windows_rule_paths.h"

namespace maior::rules {

// What one exact name means to the matcher.
struct NameEntry {
  std::vector<std::uint16_t> rules;  // rules with this `name` and no `path`, best first
  std::uint64_t markers = 0;         // bits of the names that `ancestor_has` asks for
  std::uint64_t facts = 0;           // `ancestor_name` facts for the places below
};

struct PatternInfo {
  PathPattern pattern;
  std::vector<std::uint16_t> rules;  // rules with this `path`, best first
  std::uint64_t facts = 0;           // `ancestor_path` facts for the places below
};

// An `ancestor_has` condition: a folder whose children have all these markers gives the fact.
struct MarkerFact {
  std::uint64_t markers = 0;
  std::uint64_t fact = 0;
};

// A rule without a name or a path: a folder whose children have all these markers is a candidate.
struct InsideAnchor {
  std::uint64_t markers = 0;
  std::uint16_t rule = 0;
};

struct CompiledRule {
  std::string id;  // full id
  const Group* group = nullptr;
  const Rule* source = nullptr;
  Kind kind = Kind::any;
  bool user = false;
  std::vector<std::string> names;  // checked when a path made the place a candidate
  std::uint64_t facts = 0;         // all of them must hold
  std::uint64_t absent_facts = 0;  // none of them may hold
  std::vector<std::unique_ptr<Check>> checks;
};

// The rules of a catalog with the settings applied, ready for the matcher. Index order is the
// precedence: a lower index wins.
class RuleSet {
 public:
  static constexpr std::size_t kMaxRules = 60000;

  // Rules that do not fit (too many facts) are left out with an error.
  [[nodiscard]] static std::shared_ptr<const RuleSet> compile(
      std::shared_ptr<const Catalog> catalog, const Settings& settings, std::string home,
      std::vector<LoadError>& errors, std::optional<os::WindowsRulePaths> windows = std::nullopt);

  [[nodiscard]] std::span<const CompiledRule> rules() const { return rules_; }
  [[nodiscard]] const CompiledRule& rule(std::size_t index) const { return rules_[index]; }
  [[nodiscard]] std::optional<std::size_t> find(std::string_view full_id) const;
  [[nodiscard]] const Catalog& catalog() const { return *catalog_; }
  [[nodiscard]] const std::shared_ptr<const Catalog>& shared_catalog() const { return catalog_; }
  [[nodiscard]] const std::string& home() const { return home_; }

  [[nodiscard]] const NameEntry* lookup(std::string_view name) const;
  [[nodiscard]] std::span<const PatternInfo> patterns() const { return patterns_; }
  [[nodiscard]] std::span<const MarkerFact> marker_facts() const { return marker_facts_; }
  // Rules whose names have a wildcard: tested on every place.
  [[nodiscard]] std::span<const std::uint16_t> glob_rules() const { return glob_rules_; }
  [[nodiscard]] std::span<const InsideAnchor> inside_anchors() const { return inside_anchors_; }
  [[nodiscard]] bool names_match(const CompiledRule& rule, std::string_view name) const;

 private:
  friend class Compiler;

  struct Slot {
    std::uint64_t hash = 0;
    std::uint32_t entry = UINT32_MAX;
  };

  NameEntry& entry(const std::string& name);
  void build_table();

  std::shared_ptr<const Catalog> catalog_;
  std::string home_;
  std::vector<CompiledRule> rules_;
  std::vector<std::string> keys_;
  std::vector<NameEntry> entries_;
  std::vector<Slot> slots_;
  // Bit (length % 64) * 256 + first byte: most names miss here without a hash.
  std::array<std::uint64_t, 256> filter_{};
  std::vector<PatternInfo> patterns_;
  std::vector<MarkerFact> marker_facts_;
  std::vector<std::uint16_t> glob_rules_;
  std::vector<InsideAnchor> inside_anchors_;
};

}  // namespace maior::rules
