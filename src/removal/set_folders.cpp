#include "removal/set_folders.h"

#include <algorithm>
#include <map>
#include <tuple>

#include "removal/delete_set.h"
#include "util/path_root.h"

namespace maior::removal {
namespace {

std::string parent_of(const std::string& path) {
  const std::size_t slash = path.rfind('/');
  if (slash == std::string::npos) return "/";
  // The parent of a top-level folder is the root, with its slash: "/" or "C:/".
  return path.substr(0, slash + 1 == root_size(path) ? slash + 1 : slash);
}

std::size_t depth_of(const std::string& folder) {
  return is_root(folder) ? 0 : static_cast<std::size_t>(std::ranges::count(folder, '/'));
}

struct Line {
  std::uint64_t places = 0;
  bool below = false;
};

using Lines = std::map<std::string, Line>;

// The lines in the folder or below it.
std::vector<Lines::iterator> lines_in(Lines& lines, const std::string& folder) {
  std::vector<Lines::iterator> found;
  if (!is_root(folder)) {
    if (const auto self = lines.find(folder); self != lines.end()) found.push_back(self);
  }
  const std::string prefix = is_root(folder) ? folder : folder + '/';
  for (auto it = lines.lower_bound(prefix); it != lines.end() && it->first.starts_with(prefix);
       ++it) {
    found.push_back(it);
  }
  return found;
}

struct Candidate {
  std::string folder;
  std::size_t depth = 0;
  std::uint64_t places = 0;
};

// Every folder that holds a line, with the places below it; deepest first, then the crowded ones.
std::vector<Candidate> candidates_of(const Lines& lines) {
  std::map<std::string, std::uint64_t> places;
  for (const auto& [folder, line] : lines) {
    std::string at = folder;
    while (true) {
      places[at] += line.places;
      if (is_root(at)) break;
      at = parent_of(at);
    }
  }
  std::vector<Candidate> order;
  order.reserve(places.size());
  for (const auto& [folder, count] : places) {
    order.push_back({.folder = folder, .depth = depth_of(folder), .places = count});
  }
  std::ranges::sort(order, [](const Candidate& a, const Candidate& b) {
    return std::tie(b.depth, b.places, a.folder) < std::tie(a.depth, a.places, b.folder);
  });
  return order;
}

// Merges lines in the folder into one line for the folder, the most crowded first, until only
// `limit` lines are left. A line inside a "below" line stays out of a partial merge: its places
// belong to the deepest line that holds them.
void merge_in(Lines& lines, const std::string& folder, std::size_t limit) {
  const std::vector<Lines::iterator> inside = lines_in(lines, folder);
  if (inside.size() < 2) return;
  const std::size_t merge = std::min(inside.size(), lines.size() - limit + 1);
  std::vector<Lines::iterator> holders;
  for (const auto line : inside) {
    if (line->second.below && line->first != folder) holders.push_back(line);
  }
  std::vector<Lines::iterator> free;
  for (const auto line : inside) {
    const bool held = std::ranges::any_of(holders, [&](Lines::iterator holder) {
      return holder != line && is_inside(line->first, holder->first);
    });
    if (!held) free.push_back(line);
  }
  std::vector<Lines::iterator> chosen = free.size() >= merge ? free : inside;
  std::ranges::stable_sort(chosen, [&](Lines::iterator a, Lines::iterator b) {
    const bool a_self = a->first == folder;
    const bool b_self = b->first == folder;
    if (a_self != b_self) return a_self;
    return a->second.places > b->second.places;
  });
  if (chosen.size() > merge && free.size() >= merge) chosen.resize(merge);
  Line merged;
  for (const auto line : chosen) {
    merged.places += line->second.places;
    merged.below = merged.below || line->second.below || line->first != folder;
  }
  for (const auto line : chosen) lines.erase(line);
  lines[folder] = merged;
}

}  // namespace

std::vector<SetFolder> group_folders(std::span<const std::string> places, std::size_t limit) {
  limit = std::max<std::size_t>(limit, 1);
  Lines lines;
  for (const std::string& place : places) ++lines[parent_of(place)].places;
  if (lines.size() > limit) {
    for (const Candidate& candidate : candidates_of(lines)) {
      if (lines.size() <= limit) break;
      merge_in(lines, candidate.folder, limit);
    }
  }
  std::vector<SetFolder> result;
  result.reserve(lines.size());
  for (const auto& [folder, line] : lines) {
    result.push_back({.path = folder, .places = line.places, .below = line.below});
  }
  std::ranges::stable_sort(result, std::ranges::greater{}, &SetFolder::places);
  return result;
}

std::string with_home(const std::string& path, const std::string& home) {
  if (home.empty() || is_root(home)) return path;
  if (path == home) return "~";
  if (path.starts_with(home) && path[home.size()] == '/') return "~" + path.substr(home.size());
  return path;
}

}  // namespace maior::removal
