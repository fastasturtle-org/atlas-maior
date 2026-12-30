#include "rules/matcher.h"

#include <algorithm>
#include <deque>
#include <optional>
#include <unordered_map>

#include "scan/windows_rule_paths.h"

namespace maior::rules {
namespace {

using tree::NodeRef;

constexpr std::uint16_t kNone = UINT16_MAX;

struct Pos {
  std::uint16_t pattern = 0;
  std::uint16_t part = 0;

  auto operator<=>(const Pos&) const = default;
};

// What the walk knows at a place. Immutable once made; many places share one.
struct Context {
  std::uint64_t facts = 0;           // given by the places above
  std::vector<Pos> live;             // patterns that go on below this place
  std::vector<std::uint16_t> full;   // patterns that match this place
  std::vector<std::uint16_t> above;  // rules of the places above
};

// A context made from another one by facts and a rule only: many folders make the same.
struct DerivedKey {
  const void* base = nullptr;
  std::uint64_t facts = 0;
  std::uint16_t rule = 0;

  bool operator==(const DerivedKey&) const = default;
};

struct DerivedHash {
  std::size_t operator()(const DerivedKey& key) const {
    std::size_t hash = std::hash<const void*>()(key.base);
    hash ^= std::hash<std::uint64_t>()(key.facts) + 0x9e3779b97f4a7c15ULL + (hash << 6);
    hash ^= key.rule;
    return hash;
  }
};

struct Frame {
  std::uint32_t node = 0;
  NodeRef parent;
  const Context* context = nullptr;
  const NameEntry* entry = nullptr;
};

class Walk {
 public:
  Walk(const tree::Tree& tree, const RuleSet& rules) : tree_(tree), rules_(rules) {}

  bool run(const std::stop_token& stop) {
    if (tree_.empty()) return true;
    std::string_view name;
    stack_.push_back(Frame{.node = 0, .parent = tree::kNoNode, .context = root_context(name)});
    stack_.back().entry = rules_.lookup(name);
    root_name_ = name;
    std::size_t steps = 0;
    while (!stack_.empty()) {
      if ((++steps & 4095) == 0 && stop.stop_requested()) return false;
      const Frame frame = stack_.back();
      stack_.pop_back();
      visit(frame);
    }
    return true;
  }

  std::vector<Match> take() { return std::move(matches_); }

 private:
  // The root's name in the tree is its path: the folders above it give facts and path states.
  const Context* root_context(std::string_view& name) {
    Context& context = contexts_.emplace_back();
    for (std::size_t p = 0; p < rules_.patterns().size(); ++p) {
      add_closure(context.live, Pos{.pattern = static_cast<std::uint16_t>(p), .part = 0});
    }
    std::ranges::sort(context.live);
    const std::vector<std::string_view> parts = path_parts(tree_.name(tree::kRoot));
    for (std::size_t i = 0; i < parts.size(); ++i) {
      if (i > 0) {
        if (const NameEntry* entry = rules_.lookup(parts[i - 1])) context.facts |= entry->facts;
      }
      context.facts |= path_facts(context.full);
      auto [live, full] = advance(context.live, parts[i]);
      context.live = std::move(live);
      context.full = std::move(full);
    }
    name = parts.empty() ? std::string_view() : parts.back();
    return &context;
  }

  void add_closure(std::vector<Pos>& out, Pos pos) const {
    const auto& parts = rules_.patterns()[pos.pattern].pattern.parts;
    while (true) {
      if (std::ranges::find(out, pos) == out.end()) out.push_back(pos);
      if (pos.part >= parts.size() || parts[pos.part].type != PathPart::Type::any_folders) break;
      ++pos.part;
    }
  }

  std::pair<std::vector<Pos>, std::vector<std::uint16_t>> advance(std::span<const Pos> live,
                                                                  std::string_view name) const {
    std::vector<Pos> next;
    std::optional<std::string> key;
    for (const Pos pos : live) {
      const auto& pattern = rules_.patterns()[pos.pattern].pattern;
      if (pos.part >= pattern.parts.size()) continue;
      const PathPart& part = pattern.parts[pos.part];
      switch (part.type) {
        case PathPart::Type::any_folders:
          add_closure(next, pos);
          break;
        case PathPart::Type::literal:
        case PathPart::Type::glob: {
          std::string_view candidate = name;
          if (pattern.windows_case) {
            if (!key) key = os::windows_case_key(name);
            candidate = *key;
          }
          if (part.type == PathPart::Type::literal ? part.text == candidate
                                                   : glob_match(part.text, candidate)) {
            add_closure(next, Pos{pos.pattern, static_cast<std::uint16_t>(pos.part + 1)});
          }
          break;
        }
      }
    }
    std::vector<std::uint16_t> full;
    std::erase_if(next, [&](const Pos pos) {
      if (pos.part < rules_.patterns()[pos.pattern].pattern.parts.size()) return false;
      if (!std::ranges::contains(full, pos.pattern)) full.push_back(pos.pattern);
      return true;
    });
    std::ranges::sort(next);
    std::ranges::sort(full);
    return {std::move(next), std::move(full)};
  }

  std::uint64_t path_facts(std::span<const std::uint16_t> full) const {
    std::uint64_t facts = 0;
    for (const std::uint16_t pattern : full) facts |= rules_.patterns()[pattern].facts;
    return facts;
  }

  std::string_view name_of(NodeRef node) const {
    return node == tree::kRoot ? root_name_ : tree_.name(node);
  }

  bool holds(const CompiledRule& rule, NodeRef node, NodeRef parent, const Context& context,
             bool check_names) const {
    if (rule.kind == Kind::file && tree_.is_dir(node)) return false;
    if (rule.kind == Kind::folder && !tree_.is_dir(node)) return false;
    if ((context.facts & rule.facts) != rule.facts) return false;
    if ((context.facts & rule.absent_facts) != 0) return false;
    if (check_names && !rules_.names_match(rule, name_of(node))) return false;
    const Place place{.tree = tree_, .node = node, .parent = parent};
    return std::ranges::all_of(
        rule.checks, [&](const std::unique_ptr<Check>& check) { return check->holds(place); });
  }

  std::uint16_t first_holding(std::span<const std::uint16_t> candidates, std::uint16_t best,
                              NodeRef node, NodeRef parent, const Context& context,
                              bool check_names) const {
    for (const std::uint16_t rule : candidates) {
      if (rule >= best) break;
      if (holds(rules_.rule(rule), node, parent, context, check_names)) return rule;
    }
    return best;
  }

  std::uint16_t decide(NodeRef node, NodeRef parent, const Context& context, const NameEntry* entry,
                       std::uint64_t markers = 0) const {
    std::uint16_t best = kNone;
    if (markers != 0) {
      for (const InsideAnchor& anchor : rules_.inside_anchors()) {
        if (anchor.rule >= best) break;
        if ((markers & anchor.markers) == anchor.markers &&
            holds(rules_.rule(anchor.rule), node, parent, context, false)) {
          best = anchor.rule;
        }
      }
    }
    if (entry != nullptr) best = first_holding(entry->rules, best, node, parent, context, false);
    for (const std::uint16_t pattern : context.full) {
      best = first_holding(rules_.patterns()[pattern].rules, best, node, parent, context, true);
    }
    if (!rules_.glob_rules().empty()) {
      best = first_holding(rules_.glob_rules(), best, node, parent, context, true);
    }
    return best;
  }

  void record(NodeRef node, std::uint16_t rule, const Context& context) {
    if (rule == kNone) return;
    matches_.push_back(Match{.node = node.value(),
                             .rule = rule,
                             .repeated = std::ranges::contains(context.above, rule)});
  }

  void visit(const Frame& frame) {
    const NodeRef node(frame.node);
    const Context& context = *frame.context;
    const tree::ChildRange children = tree_.children(node);
    entries_.clear();
    std::uint64_t markers = 0;
    for (const NodeRef child : children) {
      const NameEntry* entry = rules_.lookup(tree_.name(child));
      if (entry != nullptr) markers |= entry->markers;
      entries_.push_back(entry);
    }

    const std::uint16_t rule = decide(node, frame.parent, context, frame.entry, markers);
    record(node, rule, context);
    if (children.empty()) return;

    std::uint64_t facts = context.facts | path_facts(context.full);
    if (frame.entry != nullptr) facts |= frame.entry->facts;
    if (markers != 0) {
      for (const MarkerFact& marker : rules_.marker_facts()) {
        if ((markers & marker.markers) == marker.markers) facts |= marker.fact;
      }
    }
    const Context* base = &context;
    if (rule != kNone || facts != context.facts || !context.live.empty() || !context.full.empty()) {
      const DerivedKey key{.base = &context, .facts = facts, .rule = rule};
      const auto [found, inserted] = derived_.try_emplace(key, nullptr);
      if (inserted) {
        Context& made = contexts_.emplace_back();
        made.facts = facts;
        made.above = context.above;
        if (rule != kNone) made.above.push_back(rule);
        found->second = &made;
      }
      base = found->second;
    }

    std::size_t i = 0;
    for (const NodeRef child : children) {
      const NameEntry* entry = entries_[i++];
      const Context* own = base;
      if (!context.live.empty()) {
        auto [live, full] = advance(context.live, tree_.name(child));
        if (!live.empty() || !full.empty()) {
          Context& made = contexts_.emplace_back(*base);
          made.live = std::move(live);
          made.full = std::move(full);
          own = &made;
        }
      }
      if (tree_.is_dir(child)) {
        stack_.push_back(
            Frame{.node = child.value(), .parent = node, .context = own, .entry = entry});
      } else if (entry != nullptr || !own->full.empty() || !rules_.glob_rules().empty()) {
        record(child, decide(child, node, *own, entry), *own);
      }
    }
  }

  const tree::Tree& tree_;
  const RuleSet& rules_;
  std::string_view root_name_;
  std::deque<Context> contexts_;
  std::unordered_map<DerivedKey, const Context*, DerivedHash> derived_;
  std::vector<Frame> stack_;
  std::vector<const NameEntry*> entries_;
  std::vector<Match> matches_;
};

}  // namespace

std::shared_ptr<const Index> match(const tree::Tree& tree, std::shared_ptr<const RuleSet> rules,
                                   std::stop_token stop) {
  Walk walk(tree, *rules);
  if (!walk.run(stop)) return nullptr;
  return std::make_shared<const Index>(std::move(rules), walk.take(), tree);
}

}  // namespace maior::rules
