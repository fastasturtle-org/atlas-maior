#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "tree/tree.h"

namespace maior::query {

// The words of a query, split at spaces, in the search form of util/fold.h: lower case, composed
// letters split into letter and combining marks. A name is folded the same way before it is
// compared, so case and composed or decomposed letters make no difference.
class SearchQuery {
 public:
  explicit SearchQuery(std::string_view text);

  [[nodiscard]] const std::vector<std::string>& words() const { return words_; }
  // The words joined by one space: a name equal to it ranks first.
  [[nodiscard]] const std::string& joined() const { return joined_; }
  // Letters of joined(): a letter with its combining marks counts one.
  [[nodiscard]] std::size_t characters() const;

  // `scratch` is a buffer that the caller reuses from name to name.
  [[nodiscard]] bool matches(std::string_view name, std::string& scratch) const;
  [[nodiscard]] bool matches(std::string_view name) const;

 private:
  [[nodiscard]] bool matches_folded(std::string_view name, std::string& scratch) const;

  std::vector<std::string> words_;
  std::vector<std::size_t> longest_first_;
  std::string joined_;
  bool any_non_ascii_ = false;
};

enum class MatchGroup : std::uint8_t { exact = 0, prefix = 1, other = 2 };

[[nodiscard]] MatchGroup match_group(const SearchQuery& query, std::string_view name,
                                     std::string& scratch);
[[nodiscard]] MatchGroup match_group(const SearchQuery& query, std::string_view name);

struct SearchOptions {
  std::size_t limit = 50;
  tree::NodeRef under = tree::kRoot;
  std::size_t threads = 0;  // 0: by the size of the subtree and the cores
};

struct SearchResult {
  std::vector<tree::NodeRef> items;  // best first
  std::uint64_t total = 0;           // all matches, not only the items
};

// Items inside `under` (not `under` itself) whose name has every word of the query: exact names
// first, then names that start with the first word, then the rest; largest first in each group,
// then by id.
[[nodiscard]] SearchResult search(const tree::Tree& tree, const SearchQuery& query,
                                  const SearchOptions& options = {});

}  // namespace maior::query
