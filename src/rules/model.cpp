#include "rules/model.h"

#include <algorithm>
#include <array>

namespace maior::rules {
namespace {

constexpr std::array<std::string_view, 4> kLabels{"auto", "name", "title", "both"};
constexpr std::array<std::string_view, 3> kProbes{"", "line-file", "json-key"};

}  // namespace

std::string_view label_name(Label label) { return kLabels[static_cast<std::size_t>(label)]; }

std::optional<Label> parse_label(std::string_view name) {
  for (std::size_t i = 0; i < kLabels.size(); ++i) {
    if (kLabels[i] == name) return static_cast<Label>(i);
  }
  return std::nullopt;
}

std::string_view probe_name(Probe probe) { return kProbes[static_cast<std::size_t>(probe)]; }

std::optional<Probe> parse_probe(std::string_view name) {
  for (std::size_t i = 1; i < kProbes.size(); ++i) {
    if (kProbes[i] == name) return static_cast<Probe>(i);
  }
  return std::nullopt;
}

std::string full_id(std::string_view group, std::string_view rule) {
  std::string id(group);
  id += '/';
  id += rule;
  return id;
}

bool valid_id(std::string_view id) {
  return !id.empty() && id.size() <= 64 && std::ranges::all_of(id, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
  });
}

}  // namespace maior::rules
