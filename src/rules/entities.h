#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "rules/index.h"
#include "tree/tree.h"

namespace maior::rules {

enum class ProbeState : std::uint8_t { none, ready, failed, skipped };

[[nodiscard]] std::string_view probe_state_name(ProbeState state);

struct ProbeFact {
  Probe kind = Probe::none;
  ProbeState state = ProbeState::none;
  std::string text;            // cleaned, at most 200 bytes
  std::optional<bool> exists;  // of the path in `text`; none when not checked
};

// One thing: the places of one key.
struct Thing {
  std::string key;
  std::string family;  // empty: none
  std::string unit;
  std::uint64_t total = 0;  // a place inside another place of the same thing counts once
  std::uint32_t places = 0;
};

struct NamedPlace {
  std::uint32_t node = 0;
  std::uint16_t rule = 0;
  std::uint32_t thing = 0;  // index in Entities::things
  std::string name;
  ProbeFact fact;
};

// The named places of one rules result: few (one per place of an `entity` rule), immutable.
class Entities {
 public:
  Entities(std::vector<NamedPlace> places, std::vector<Thing> things);

  [[nodiscard]] std::span<const NamedPlace> places() const { return places_; }  // by node
  [[nodiscard]] const Thing& thing(const NamedPlace& place) const { return things_[place.thing]; }
  [[nodiscard]] const NamedPlace* find(tree::NodeRef node) const;
  [[nodiscard]] bool empty() const { return places_.empty(); }
  // Probes run, files read.
  std::uint32_t probed = 0;

 private:
  std::vector<NamedPlace> places_;
  std::vector<Thing> things_;
};

// The file reads of the probes; see probe_read.h for the real ones.
struct ProbeIo {
  // The first bytes of a file of fixed name inside the place.
  std::function<std::expected<std::string, std::error_code>(tree::NodeRef place,
                                                            std::string_view file)>
      read_head;
  // Whether an absolute path under the home folder exists; none when not checked.
  std::function<std::optional<bool>(std::string_view path)> exists;
};

struct ProbeLimits {
  std::size_t places = 2000;
  std::chrono::milliseconds time{250};
  // More named places than this: the largest are named, the rest stay plain places.
  std::size_t named = 5000;
};

// Names the places of `entity` rules; without `io` no probe runs (their places are skipped).
// nullptr when stopped.
[[nodiscard]] std::shared_ptr<const Entities> name_places(const Index& index,
                                                          const tree::Tree& tree,
                                                          const ProbeIo* io = nullptr,
                                                          ProbeLimits limits = {},
                                                          std::stop_token stop = {});

// The value that the probe of a rule reads from the first bytes of its file, as it is; none when
// the file has none.
[[nodiscard]] std::optional<std::string> probe_value(const Entity& entity, std::string_view head);

// The fact of a value: cleaned for the page. The existence of the path is checked by the caller,
// and only on the value itself: `exists` stays none here.
[[nodiscard]] ProbeFact read_fact(const Entity& entity, std::string_view head);

// The first string value of a top-level key of a JSON object; none when not in the text.
[[nodiscard]] std::optional<std::string> json_string(std::string_view text, std::string_view key);

}  // namespace maior::rules
