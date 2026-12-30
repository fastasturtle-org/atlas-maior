#include "rules/rule_set.h"

#include <algorithm>
#include <bit>
#include <format>
#include <map>
#include <tuple>

#include "util/path_root.h"

namespace maior::rules {
namespace {

constexpr std::size_t kMaxBits = 64;

std::uint64_t name_hash(std::string_view name) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const char c : name) {
    hash ^= static_cast<unsigned char>(c);
    hash *= 1099511628211ULL;
  }
  return hash;
}

std::size_t filter_bit(std::string_view name) {
  return (name.size() % 64) * 256 + static_cast<unsigned char>(name.front());
}

// What a rule asks of the ancestors, before bits are given out.
class Requests final : public RuleBuilder {
 public:
  void add_check(std::unique_ptr<Check> check) override { checks.push_back(std::move(check)); }
  void ancestor_has(std::span<const std::string> names) override {
    std::vector<std::string> sorted(names.begin(), names.end());
    std::ranges::sort(sorted);
    sorted.erase(std::ranges::unique(sorted).begin(), sorted.end());
    has.push_back(std::move(sorted));
  }
  void ancestor_name(std::span<const std::string> names, bool absent) override {
    std::vector<std::string> sorted(names.begin(), names.end());
    std::ranges::sort(sorted);
    (absent ? unnamed : named).push_back(std::move(sorted));
  }
  void ancestor_path(std::string_view pattern) override { paths.emplace_back(pattern); }
  void child_names(std::span<const std::string> names) override {
    for (const std::string& name : names) {
      if (!has_wildcard(name)) children.push_back(name);
    }
  }

  std::vector<std::unique_ptr<Check>> checks;
  std::vector<std::vector<std::string>> has;
  std::vector<std::vector<std::string>> named;
  std::vector<std::vector<std::string>> unnamed;
  std::vector<std::string> paths;
  std::vector<std::string> children;
};

// The place is not right in the home folder.
class NotRightInHome final : public Check {
 public:
  explicit NotRightInHome(std::string home)
      : home_(std::move(home)), base_(home_.substr(home_.rfind('/') + 1)) {}

  [[nodiscard]] bool holds(const Place& place) const override {
    if (place.parent == tree::kNoNode) return true;
    // Most parents differ by name; only those of the same name need their path.
    if (place.parent != tree::kRoot && place.tree.name(place.parent) != base_) return true;
    return place.tree.path(place.parent) != home_;
  }

 private:
  std::string home_;
  std::string base_;
};

bool has_markers(const Rule& rule) {
  return std::ranges::any_of(
      rule.conditions, [](const Condition& c) { return c.key == "next_to" || c.key == "inside"; });
}

struct Candidate {
  const Group* group = nullptr;
  const Rule* rule = nullptr;
  std::size_t order = 0;
  int specific = 0;
  std::size_t fixed = 0;  // bytes that are not wildcards, in the longest pattern
  std::size_t conditions = 0;
};

std::size_t fixed_bytes(const std::vector<std::string>& patterns) {
  std::size_t most = 0;
  for (const std::string& pattern : patterns) {
    most = std::max<std::size_t>(
        most, pattern.size() - static_cast<std::size_t>(std::ranges::count_if(
                                   pattern, [](char c) { return c == '*' || c == '?'; })));
  }
  return most;
}

Candidate candidate(const Group& group, const Rule& rule, std::size_t order) {
  Candidate c{.group = &group, .rule = &rule, .order = order};
  if (!rule.paths.empty()) {
    c.specific =
        std::ranges::all_of(rule.paths, [](const std::string& p) { return !has_wildcard(p); }) ? 3
                                                                                               : 2;
    c.fixed = fixed_bytes(rule.paths);
  } else {
    c.specific = 1;
    c.fixed = fixed_bytes(rule.names);
  }
  c.conditions = (rule.names.empty() ? 0 : 1) + (rule.paths.empty() ? 0 : 1) +
                 (rule.kind == Kind::any ? 0 : 1) + rule.conditions.size();
  return c;
}

bool before(const Candidate& a, const Candidate& b) {
  const auto key = [](const Candidate& c) {
    return std::tuple(!c.group->builtin, c.specific, c.fixed, c.conditions);
  };
  if (key(a) != key(b)) return key(a) > key(b);
  return a.order < b.order;
}

std::string windows_folder(std::string_view root) {
  if (root.ends_with('/')) root.remove_suffix(1);
  if (!full_path(root) || root.ends_with('/') || has_wildcard(root) ||
      root.find_first_of("\\:", 2) != root.npos || root.contains('\0') || !check_path(root))
    return {};
  return os::windows_case_key(root);
}

// Only the embedded Windows group uses default paths as templates for known folders.
void windows_paths(std::string_view text, const os::WindowsRulePaths& paths,
                   std::vector<std::string>& result) {
  const auto add = [&](std::string root, std::string_view suffix) {
    if (root.empty()) return;
    root += os::windows_case_key(suffix);
    if (!std::ranges::contains(result, root)) result.push_back(std::move(root));
  };
  if (text == "/hiberfil.sys" || text == "/pagefile.sys" || text == "/swapfile.sys") {
    const auto windows = windows_folder(paths.windows);
    if (!windows.empty()) add(windows.substr(0, 2), text);
    return;
  }
  constexpr std::string_view temp = "~/AppData/Local/Temp";
  if (text == temp) add(windows_folder(paths.local), "/Temp");
  if (text == temp || text.starts_with("~/AppData/Local/Temp/")) {
    const auto key = windows_folder(paths.temp);
    if (key.empty()) return;
    for (const auto* other :
         {&paths.profile, &paths.local, &paths.roaming, &paths.windows, &paths.system,
          &paths.system_x86, &paths.program_files, &paths.program_files_x86, &paths.program_data,
          &paths.user_programs}) {
      const auto protected_root = windows_folder(*other);
      if (key == protected_root || protected_root.starts_with(key + '/')) return;
    }
    add(key, text.substr(temp.size()));
    return;
  }
  const std::pair<std::string_view, std::string_view> roots[] = {
      {"/Windows/System32", paths.system},
      {"/Windows/SysWOW64", paths.system_x86},
      {"/Windows", paths.windows},
      {"/Program Files", paths.program_files},
      {"/Program Files (x86)", paths.program_files_x86},
      {"/ProgramData", paths.program_data},
      {"~/AppData/Local/Programs", paths.user_programs},
      {"~/AppData/Local", paths.local},
      {"~/AppData/Roaming", paths.roaming},
      {"~", paths.profile}};
  for (const auto& [prefix, root] : roots) {
    if (!text.starts_with(prefix)) continue;
    const auto suffix = text.substr(prefix.size());
    if (!suffix.empty() && !suffix.starts_with('/')) continue;
    add(windows_folder(root), suffix);
    return;
  }
}

}  // namespace

class Compiler {
 public:
  Compiler(RuleSet& set, std::vector<LoadError>& errors,
           std::optional<os::WindowsRulePaths> windows)
      : set_(set), errors_(errors), windows_(std::move(windows)) {}

  void add(const Candidate& c) {
    const Rule& rule = *c.rule;
    CompiledRule compiled{.id = full_id(c.group->id, rule.id),
                          .group = c.group,
                          .source = &rule,
                          .kind = rule.kind,
                          .user = !c.group->builtin,
                          .names = rule.names};
    std::vector<PathPattern> paths;
    const bool windows = c.group->builtin && c.group->id == "windows";
    std::vector<std::string> resolved;
    if (windows && !rule.paths.empty()) {
      if (!windows_) windows_ = os::windows_rule_paths();
      for (const auto& text : rule.paths) windows_paths(text, *windows_, resolved);
      if (resolved.empty()) return;
    }
    const auto& path_texts = windows ? resolved : rule.paths;
    for (const std::string& text : path_texts) {
      auto pattern = compile_path(text, set_.home_);
      if (!pattern) return refuse(compiled, std::format("'path': {}", pattern.error()));
      pattern->windows_case = windows;
      paths.push_back(std::move(*pattern));
    }
    Requests requests;
    for (const Condition& condition : rule.conditions) {
      if (const ConditionKind* kind = find_condition(condition.key)) {
        kind->compile(condition.values, requests);
      }
    }
    std::vector<PathPattern> ancestor_paths;
    for (const std::string& text : requests.paths) {
      auto pattern = compile_path(text, set_.home_);
      if (!pattern) return refuse(compiled, std::format("'ancestor_path': {}", pattern.error()));
      ancestor_paths.push_back(std::move(*pattern));
    }
    const bool anchored = rule.paths.empty() && rule.names.empty();
    if (anchored && requests.children.empty()) {
      return refuse(compiled, "it needs 'name', 'path' or an exact name in 'inside'");
    }
    if (!anchored) requests.children.clear();
    if (!fits(requests)) {
      return refuse(compiled, "too many ancestor conditions in all rules (64 at most)");
    }

    const auto index = static_cast<std::uint16_t>(set_.rules_.size());
    for (const auto& names : requests.has) compiled.facts |= has_fact(names);
    for (const auto& names : requests.named) compiled.facts |= name_fact(names);
    for (const auto& names : requests.unnamed) compiled.absent_facts |= name_fact(names);
    for (std::size_t i = 0; i < ancestor_paths.size(); ++i) {
      compiled.facts |= path_fact(requests.paths[i], std::move(ancestor_paths[i]));
    }
    compiled.checks = std::move(requests.checks);
    if (has_markers(rule) && !rule.home_child && set_.home_.size() > 1) {
      compiled.checks.push_back(std::make_unique<NotRightInHome>(set_.home_));
    }
    if (anchored) {
      set_.inside_anchors_.push_back(
          InsideAnchor{.markers = marker_bits(requests.children), .rule = index});
    } else if (!paths.empty()) {
      for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto& key = path_texts[i];
        pattern(windows ? "windows:" + key : key, std::move(paths[i])).rules.push_back(index);
      }
    } else {
      bool glob = false;
      for (const std::string& name : rule.names) {
        if (has_wildcard(name)) {
          glob = true;
        } else {
          set_.entry(name).rules.push_back(index);
        }
      }
      if (glob) set_.glob_rules_.push_back(index);
    }
    set_.rules_.push_back(std::move(compiled));
  }

 private:
  void refuse(const CompiledRule& rule, std::string message) {
    errors_.push_back(LoadError{
        .file = rule.group->file,
        .key = rule.source->id,
        .message = std::format("rule '{}' is left out: {}", rule.id, std::move(message))});
  }

  static std::string key_of(std::span<const std::string> names) {
    std::string key;
    for (const std::string& name : names) {
      key += name;
      key += '/';
    }
    return key;
  }

  bool fits(const Requests& requests) const {
    std::size_t facts = facts_.size();
    std::size_t markers = markers_.size();
    std::map<std::string, int> new_markers;
    for (const auto& names : requests.has) {
      if (!facts_.contains("has:" + key_of(names))) ++facts;
      for (const std::string& name : names) {
        if (!markers_.contains(name) && new_markers.emplace(name, 0).second) ++markers;
      }
    }
    for (const std::string& name : requests.children) {
      if (!markers_.contains(name) && new_markers.emplace(name, 0).second) ++markers;
    }
    for (const auto& names : requests.named) {
      if (!facts_.contains("name:" + key_of(names))) ++facts;
    }
    for (const auto& names : requests.unnamed) {
      if (!facts_.contains("name:" + key_of(names))) ++facts;
    }
    for (const std::string& path : requests.paths) {
      if (!facts_.contains("path:" + path)) ++facts;
    }
    return facts <= kMaxBits && markers <= kMaxBits;
  }

  std::uint64_t fact(const std::string& key, bool& made) {
    const auto [at, inserted] = facts_.emplace(key, std::uint64_t{1} << facts_.size());
    made = inserted;
    return at->second;
  }

  std::uint64_t marker_bits(std::span<const std::string> names) {
    std::uint64_t bits = 0;
    for (const std::string& name : names) {
      const auto [at, inserted] = markers_.emplace(name, std::uint64_t{1} << markers_.size());
      if (inserted) set_.entry(name).markers |= at->second;
      bits |= at->second;
    }
    return bits;
  }

  std::uint64_t has_fact(const std::vector<std::string>& names) {
    bool made = false;
    const std::uint64_t bit = fact("has:" + key_of(names), made);
    if (made) set_.marker_facts_.push_back(MarkerFact{.markers = marker_bits(names), .fact = bit});
    return bit;
  }

  std::uint64_t name_fact(const std::vector<std::string>& names) {
    bool made = false;
    const std::uint64_t bit = fact("name:" + key_of(names), made);
    if (made) {
      for (const std::string& name : names) set_.entry(name).facts |= bit;
    }
    return bit;
  }

  std::uint64_t path_fact(const std::string& text, PathPattern compiled) {
    bool made = false;
    const std::uint64_t bit = fact("path:" + text, made);
    if (made) pattern(text, std::move(compiled)).facts |= bit;
    return bit;
  }

  PatternInfo& pattern(const std::string& text, PathPattern compiled) {
    const auto [at, inserted] = patterns_.emplace(text, set_.patterns_.size());
    if (inserted) set_.patterns_.push_back(PatternInfo{.pattern = std::move(compiled)});
    return set_.patterns_[at->second];
  }

  RuleSet& set_;
  std::vector<LoadError>& errors_;
  std::optional<os::WindowsRulePaths> windows_;
  std::map<std::string, std::uint64_t> facts_;
  std::map<std::string, std::uint64_t> markers_;
  std::map<std::string, std::size_t> patterns_;
};

std::shared_ptr<const RuleSet> RuleSet::compile(std::shared_ptr<const Catalog> catalog,
                                                const Settings& settings, std::string home,
                                                std::vector<LoadError>& errors,
                                                std::optional<os::WindowsRulePaths> windows) {
  auto set = std::make_shared<RuleSet>();
  set->catalog_ = std::move(catalog);
  set->home_ = std::move(home);
  std::vector<Candidate> candidates;
  std::size_t order = 0;
  for (const Group& group : set->catalog_->groups) {
    for (const Rule& rule : group.rules) {
      const std::string id = full_id(group.id, rule.id);
      if (std::ranges::contains(settings.off, id)) continue;
      candidates.push_back(candidate(group, rule, order++));
    }
  }
  std::ranges::stable_sort(candidates, before);
  if (candidates.size() > kMaxRules) candidates.resize(kMaxRules);
  Compiler compiler(*set, errors, std::move(windows));
  for (const Candidate& c : candidates) compiler.add(c);
  set->build_table();
  return set;
}

NameEntry& RuleSet::entry(const std::string& name) {
  const auto found = std::ranges::find(keys_, name);
  if (found != keys_.end()) return entries_[static_cast<std::size_t>(found - keys_.begin())];
  keys_.push_back(name);
  return entries_.emplace_back();
}

void RuleSet::build_table() {
  std::size_t size = 16;
  while (size < keys_.size() * 4) size *= 2;
  slots_.assign(size, Slot{});
  for (std::size_t i = 0; i < keys_.size(); ++i) {
    const std::uint64_t hash = name_hash(keys_[i]);
    std::size_t at = hash & (size - 1);
    while (slots_[at].entry != UINT32_MAX) at = (at + 1) & (size - 1);
    slots_[at] = Slot{.hash = hash, .entry = static_cast<std::uint32_t>(i)};
    const std::size_t bit = filter_bit(keys_[i]);
    filter_[bit / 64] |= std::uint64_t{1} << (bit % 64);
  }
}

const NameEntry* RuleSet::lookup(std::string_view name) const {
  if (name.empty()) return nullptr;
  const std::size_t bit = filter_bit(name);
  if ((filter_[bit / 64] & (std::uint64_t{1} << (bit % 64))) == 0) return nullptr;
  const std::uint64_t hash = name_hash(name);
  const std::size_t mask = slots_.size() - 1;
  for (std::size_t at = hash & mask; slots_[at].entry != UINT32_MAX; at = (at + 1) & mask) {
    if (slots_[at].hash == hash && keys_[slots_[at].entry] == name) {
      return &entries_[slots_[at].entry];
    }
  }
  return nullptr;
}

std::optional<std::size_t> RuleSet::find(std::string_view id) const {
  const auto found = std::ranges::find(rules_, id, &CompiledRule::id);
  if (found == rules_.end()) return std::nullopt;
  return static_cast<std::size_t>(found - rules_.begin());
}

bool RuleSet::names_match(const CompiledRule& rule, std::string_view name) const {
  if (rule.names.empty()) return true;
  return std::ranges::any_of(rule.names, [&](const std::string& pattern) {
    return has_wildcard(pattern) ? glob_match(pattern, name) : pattern == name;
  });
}

}  // namespace maior::rules
