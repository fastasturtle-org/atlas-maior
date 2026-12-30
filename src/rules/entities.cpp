#include "rules/entities.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>

#include "rules/pattern.h"
#include "rules/template.h"
#include "util/utf8.h"

namespace maior::rules {
namespace {

using tree::NodeRef;

constexpr std::array<std::string_view, 4> kStates{"none", "ready", "failed", "skipped"};

void append_utf8(std::string& out, char32_t code) {
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xC0 | (code >> 6));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18));
    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
}

// Just enough of JSON to find one string value: the text may end anywhere (a head of a file).
class JsonScan {
 public:
  explicit JsonScan(std::string_view text) : text_(text) {}

  std::optional<std::string> find(std::string_view key) {
    space();
    if (!take('{')) return std::nullopt;
    while (true) {
      space();
      if (peek() != '"') return std::nullopt;
      const auto name = string();
      space();
      if (!name || !take(':')) return std::nullopt;
      space();
      if (*name == key && peek() == '"') return string();
      if (!skip_value()) return std::nullopt;
      space();
      if (!take(',')) return std::nullopt;
    }
  }

 private:
  [[nodiscard]] char peek() const { return at_ < text_.size() ? text_[at_] : '\0'; }

  bool take(char c) {
    if (peek() != c) return false;
    ++at_;
    return true;
  }

  void space() {
    while (at_ < text_.size() &&
           (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r')) {
      ++at_;
    }
  }

  std::optional<std::uint32_t> hex4() {
    if (at_ + 4 > text_.size()) return std::nullopt;
    std::uint32_t value = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = text_[at_++];
      value <<= 4;
      if (c >= '0' && c <= '9') {
        value |= static_cast<std::uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        value |= static_cast<std::uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        value |= static_cast<std::uint32_t>(c - 'A' + 10);
      } else {
        return std::nullopt;
      }
    }
    return value;
  }

  std::optional<std::string> string() {
    if (!take('"')) return std::nullopt;
    std::string out;
    while (at_ < text_.size()) {
      const char c = text_[at_++];
      if (c == '"') return out;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (at_ >= text_.size()) return std::nullopt;
      const char e = text_[at_++];
      switch (e) {
        case '"':
        case '\\':
        case '/':
          out += e;
          break;
        case 'b':
          out += '\b';
          break;
        case 'f':
          out += '\f';
          break;
        case 'n':
          out += '\n';
          break;
        case 'r':
          out += '\r';
          break;
        case 't':
          out += '\t';
          break;
        case 'u': {
          auto code = hex4();
          if (!code) return std::nullopt;
          char32_t cp = *code;
          if (cp >= 0xD800 && cp < 0xDC00 && text_.substr(at_).starts_with("\\u")) {
            at_ += 2;
            const auto low = hex4();
            if (!low) return std::nullopt;
            cp = *low >= 0xDC00 && *low < 0xE000 ? 0x10000 + ((cp - 0xD800) << 10) + (*low - 0xDC00)
                                                 : 0xFFFD;
          } else if (cp >= 0xD800 && cp < 0xE000) {
            cp = 0xFFFD;
          }
          append_utf8(out, cp);
          break;
        }
        default:
          return std::nullopt;
      }
    }
    return std::nullopt;
  }

  bool skip_value() {
    const char c = peek();
    if (c == '"') return string().has_value();
    if (c == '{' || c == '[') {
      int depth = 0;
      while (at_ < text_.size()) {
        const char d = text_[at_];
        if (d == '"') {
          if (!string()) return false;
          continue;
        }
        ++at_;
        if (d == '{' || d == '[') ++depth;
        if ((d == '}' || d == ']') && --depth == 0) return true;
      }
      return false;
    }
    const std::size_t start = at_;
    while (at_ < text_.size() &&
           std::string_view(",}] \t\r\n").find(text_[at_]) == std::string_view::npos) {
      ++at_;
    }
    return at_ > start && at_ < text_.size();
  }

  std::string_view text_;
  std::size_t at_ = 0;
};

std::string first_line(std::string_view text) {
  text = text.substr(0, text.find_first_of("\r\n"));
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return std::string(text);
}

// An absolute path under the home folder, with no empty, "." or ".." part: only such a path is
// checked, so a hostile file cannot make the server touch /net or a mount of another user.
bool checkable(std::string_view path, std::string_view home) {
  if (home.empty() || home == "/" || !path.starts_with(home) || path.size() <= home.size() ||
      path[home.size()] != '/') {
    return false;
  }
  for (const std::string_view part : path_parts(path)) {
    if (part.empty() || part == "." || part == "..") return false;
  }
  return !path.ends_with('/');
}

std::optional<std::string> filled(const std::string& text, const Parts& parts) {
  const auto pieces = parse_template(text);
  if (!pieces) return std::nullopt;
  return fill(*pieces, parts);
}

struct Naming {
  std::string name;
  std::string key;  // empty: the place alone
  std::string family;
  std::string unit;
};

Naming name_of(const CompiledRule& rule, const tree::Tree& tree, NodeRef node,
               const ProbeFact& fact) {
  const Entity& entity = *rule.source->entity;
  Parts base{{"folder", clean_fact(tree.name(node), 255)}};
  if (node != tree::kRoot) base["parent"] = clean_fact(tree.name(tree.parent(node)), 255);
  Parts parts = base;
  if (!entity.split.empty()) {
    const auto pieces = parse_split(entity.split);
    const auto found = pieces ? split_name(*pieces, tree.name(node)) : std::nullopt;
    if (found) {
      for (const auto& [part, value] : *found) {
        const auto table = rule.group->lookup.find(part);
        if (table == rule.group->lookup.end()) {
          parts[part] = clean_fact(value, 255);
        } else if (const auto word = table->second.find(value); word != table->second.end()) {
          parts[part] = word->second;
        }
      }
    }
  }
  if (fact.state == ProbeState::ready && !fact.text.empty()) {
    parts["probe"] = std::string(last_part(fact.text));
  }
  Naming naming;
  const bool gone = fact.state == ProbeState::ready && fact.exists == false;
  const std::string& main = gone && !entity.gone_name.empty() ? entity.gone_name : entity.name;
  std::optional<std::string> name = main.empty() ? rule.source->title : filled(main, parts);
  if (!name) name = filled(entity.fallback.empty() ? "{folder}" : entity.fallback, base);
  naming.name = clean_fact(name.value_or(std::string(tree.name(node))));
  if (!entity.key.empty()) naming.key = filled(entity.key, parts).value_or("");
  if (!entity.family.empty()) {
    naming.family = clean_fact(filled(entity.family, parts).value_or(""));
    if (!naming.family.empty()) naming.unit = entity.unit;
  }
  return naming;
}

}  // namespace

std::string_view probe_state_name(ProbeState state) {
  return kStates[static_cast<std::size_t>(state)];
}

Entities::Entities(std::vector<NamedPlace> places, std::vector<Thing> things)
    : places_(std::move(places)), things_(std::move(things)) {}

const NamedPlace* Entities::find(NodeRef node) const {
  const auto found = std::ranges::lower_bound(places_, node.value(), {}, &NamedPlace::node);
  if (found == places_.end() || found->node != node.value()) return nullptr;
  return &*found;
}

std::optional<std::string> json_string(std::string_view text, std::string_view key) {
  return JsonScan(text).find(key);
}

std::optional<std::string> probe_value(const Entity& entity, std::string_view head) {
  if (entity.probe == Probe::line_file) return first_line(head);
  if (entity.probe == Probe::json_key) return json_string(head, entity.json_key);
  return std::nullopt;
}

ProbeFact read_fact(const Entity& entity, std::string_view head) {
  const std::optional<std::string> value = probe_value(entity, head);
  ProbeFact fact;
  fact.text = value ? clean_fact(*value) : std::string();
  fact.state = fact.text.empty() ? ProbeState::failed : ProbeState::ready;
  return fact;
}

std::shared_ptr<const Entities> name_places(const Index& index, const tree::Tree& tree,
                                            const ProbeIo* io, ProbeLimits limits,
                                            std::stop_token stop) {
  const RuleSet& rules = index.rules();
  std::vector<NamedPlace> places;
  for (const Match& match : index.matches()) {
    if (rules.rule(match.rule).source->entity) {
      places.push_back(NamedPlace{.node = match.node, .rule = match.rule});
    }
  }
  if (places.size() > limits.named) {
    // A tree of a great many named places (a made-up one, or a rule that names too much): the
    // largest are named, so the answers stay small.
    std::ranges::stable_sort(places, [&](const NamedPlace& a, const NamedPlace& b) {
      return tree.allocated(NodeRef(a.node)) > tree.allocated(NodeRef(b.node));
    });
    places.resize(limits.named);
    std::ranges::sort(places, {}, &NamedPlace::node);
  }
  std::vector<std::size_t> probed;
  for (std::size_t i = 0; i < places.size(); ++i) {
    if (const Probe kind = rules.rule(places[i].rule).source->entity->probe; kind != Probe::none) {
      places[i].fact.kind = kind;
      places[i].fact.state = ProbeState::skipped;
      probed.push_back(i);
    }
  }

  // Largest first, within the limits; the rest keep `skipped` and their fallback name.
  std::ranges::stable_sort(probed, [&](std::size_t a, std::size_t b) {
    return tree.allocated(NodeRef(places[a].node)) > tree.allocated(NodeRef(places[b].node));
  });
  std::uint32_t reads = 0;
  if (io != nullptr) {
    const auto deadline = std::chrono::steady_clock::now() + limits.time;
    for (const std::size_t i : probed) {
      if (stop.stop_requested()) return nullptr;
      if (reads >= limits.places || std::chrono::steady_clock::now() >= deadline) break;
      NamedPlace& place = places[i];
      const CompiledRule& rule = rules.rule(place.rule);
      const Entity& entity = *rule.source->entity;
      ++reads;
      const auto head = io->read_head(NodeRef(place.node), entity.file);
      const std::optional<std::string> value = head ? probe_value(entity, *head) : std::nullopt;
      // A user rule may name any file of the place: only a path may reach the page, never the
      // first line of a file of secrets.
      const bool shown = value && (!rule.user || value->starts_with('/'));
      place.fact.text = shown ? clean_fact(*value) : std::string();
      place.fact.state = place.fact.text.empty() ? ProbeState::failed : ProbeState::ready;
      // Checked on the value as the file holds it: a path that cleaning cut or changed is not the
      // path of the checkout, and "gone" would push the user to delete a place in use.
      if (shown && place.fact.text == *value && checkable(*value, rules.home())) {
        place.fact.exists = io->exists(*value);
      }
    }
  }

  std::vector<Thing> things;
  std::map<std::string, std::uint32_t, std::less<>> by_key;
  for (NamedPlace& place : places) {
    const CompiledRule& rule = rules.rule(place.rule);
    Naming naming = name_of(rule, tree, NodeRef(place.node), place.fact);
    place.name = std::move(naming.name);
    std::string key = naming.key.empty() ? std::format("{}#{}", rule.id, place.node) : naming.key;
    const auto [found, added] = by_key.try_emplace(key, static_cast<std::uint32_t>(things.size()));
    if (added) {
      things.push_back(Thing{.key = std::move(key),
                             .family = std::move(naming.family),
                             .unit = std::move(naming.unit)});
    }
    place.thing = found->second;
  }

  // Counted once: a place inside another place of the same thing adds nothing.
  const auto thing_at = [&](NodeRef node) -> std::optional<std::uint32_t> {
    const auto found = std::ranges::lower_bound(places, node.value(), {}, &NamedPlace::node);
    if (found == places.end() || found->node != node.value()) return std::nullopt;
    return found->thing;
  };
  for (const NamedPlace& place : places) {
    Thing& thing = things[place.thing];
    ++thing.places;
    bool inner = false;
    for (NodeRef up(place.node); up != tree::kRoot && !inner;) {
      up = tree.parent(up);
      inner = thing_at(up) == place.thing;
    }
    if (!inner) thing.total += tree.allocated(NodeRef(place.node));
  }
  auto entities = std::make_shared<Entities>(std::move(places), std::move(things));
  entities->probed = reads;
  return entities;
}

}  // namespace maior::rules
