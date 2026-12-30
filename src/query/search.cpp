#include "query/search.h"

#include <algorithm>
#include <array>
#include <functional>
#include <thread>

#include "util/fold.h"

namespace maior::query {
namespace {

using tree::NodeRef;
using tree::Tree;

constexpr std::size_t kMaxThreads = 8;
// Below this many nodes per thread a thread costs more than it saves.
constexpr std::size_t kNodesPerThread = 256 * 1024;

constexpr std::array<unsigned char, 256> kFold = [] {
  std::array<unsigned char, 256> table{};
  for (std::size_t i = 0; i < table.size(); ++i) {
    table[i] = static_cast<unsigned char>(i >= 'A' && i <= 'Z' ? i + ('a' - 'A') : i);
  }
  return table;
}();

unsigned char fold(char c) { return kFold[static_cast<unsigned char>(c)]; }

// `folded` is in lower case already. A text in the search form is folded again here, which
// changes nothing.
bool equal_folded(std::string_view text, std::string_view folded) {
  if (text.size() != folded.size()) return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (fold(text[i]) != static_cast<unsigned char>(folded[i])) return false;
  }
  return true;
}

// A word that ends before a combining mark is a part of another letter: `e` is not in `é`.
bool contains_folded(std::string_view text, std::string_view folded) {
  if (folded.size() > text.size()) return false;
  const auto first = static_cast<unsigned char>(folded.front());
  const std::string_view rest = folded.substr(1);
  const std::size_t last = text.size() - folded.size();
  for (std::size_t i = 0; i <= last; ++i) {
    if (fold(text[i]) == first && equal_folded(text.substr(i + 1, rest.size()), rest) &&
        !starts_with_mark(text.substr(i + folded.size()))) {
      return true;
    }
  }
  return false;
}

struct Key {
  MatchGroup group = MatchGroup::other;
  std::uint64_t allocated = 0;
  std::uint32_t id = 0;
};

bool better(const Key& a, const Key& b) {
  if (a.group != b.group) return a.group < b.group;
  if (a.allocated != b.allocated) return a.allocated > b.allocated;
  return a.id < b.id;
}

// The best `limit` keys seen; the worst of them is on top of the heap.
class TopKeys {
 public:
  explicit TopKeys(std::size_t limit) : limit_(limit) { keys_.reserve(limit); }

  void offer(const Key& key) {
    if (keys_.size() < limit_) {
      keys_.push_back(key);
      std::ranges::push_heap(keys_, better);
    } else if (limit_ > 0 && better(key, keys_.front())) {
      std::ranges::pop_heap(keys_, better);
      keys_.back() = key;
      std::ranges::push_heap(keys_, better);
    }
  }

  [[nodiscard]] std::vector<Key>& keys() { return keys_; }

 private:
  std::size_t limit_;
  std::vector<Key> keys_;
};

struct Part {
  TopKeys top;
  std::uint64_t total = 0;
};

// The subtree of `under` without `under` itself: one range of node ids per level.
std::vector<tree::ChildRange> subtree_levels(const Tree& tree, NodeRef under) {
  std::vector<tree::ChildRange> levels;
  for (tree::ChildRange level = tree.children(under); !level.empty();
       level = tree.next_level(level)) {
    levels.push_back(level);
  }
  return levels;
}

// Searches the nodes [from, to) of the levels laid end to end.
void search_part(const Tree& tree, const SearchQuery& query,
                 const std::vector<tree::ChildRange>& levels, std::size_t from, std::size_t to,
                 Part& part) {
  std::string scratch;
  std::size_t start = 0;
  for (const tree::ChildRange& level : levels) {
    const std::size_t end = start + level.size();
    const std::size_t first = std::max(from, start);
    const std::size_t last = std::min(to, end);
    for (std::size_t i = first; i < last; ++i) {
      const NodeRef node((*level.begin()).value() + static_cast<std::uint32_t>(i - start));
      const std::string_view name = tree.name(node);
      if (!query.matches(name, scratch)) continue;
      ++part.total;
      part.top.offer({match_group(query, name, scratch), tree.allocated(node), node.value()});
    }
    start = end;
    if (start >= to) break;
  }
}

std::size_t thread_count(std::size_t nodes, std::size_t wanted) {
  if (wanted > 0) return std::min(wanted, std::max<std::size_t>(nodes, 1));
  const std::size_t cores = std::max<std::size_t>(std::thread::hardware_concurrency(), 1);
  return std::clamp<std::size_t>(nodes / kNodesPerThread, 1, std::min(cores, kMaxThreads));
}

}  // namespace

SearchQuery::SearchQuery(std::string_view text) {
  std::size_t at = 0;
  while (at < text.size()) {
    const std::size_t start = text.find_first_not_of(' ', at);
    if (start == std::string_view::npos) break;
    const std::size_t end = std::min(text.find(' ', start), text.size());
    std::string word;
    fold_append(text.substr(start, end - start), word);
    if (!joined_.empty()) joined_ += ' ';
    joined_ += word;
    if (!is_ascii(word)) any_non_ascii_ = true;
    words_.push_back(std::move(word));
    at = end;
  }
  for (std::size_t i = 0; i < words_.size(); ++i) longest_first_.push_back(i);
  std::ranges::stable_sort(longest_first_, std::greater<>(),
                           [this](std::size_t i) { return words_[i].size(); });
}

std::size_t SearchQuery::characters() const { return count_letters(joined_); }

bool SearchQuery::matches(std::string_view name, std::string& scratch) const {
  if (words_.empty()) return false;
  // Words of ASCII letters only can match the name as it is: a letter that folds to ASCII is
  // always followed by a mark, which ends no match.
  if (!any_non_ascii_) {
    return std::ranges::all_of(longest_first_,
                               [&](std::size_t i) { return contains_folded(name, words_[i]); });
  }
  return matches_folded(name, scratch);
}

bool SearchQuery::matches_folded(std::string_view name, std::string& scratch) const {
  if (is_ascii(name)) return false;
  scratch.clear();
  fold_append(name, scratch);
  return std::ranges::all_of(longest_first_,
                             [&](std::size_t i) { return contains_folded(scratch, words_[i]); });
}

bool SearchQuery::matches(std::string_view name) const {
  std::string scratch;
  return matches(name, scratch);
}

MatchGroup match_group(const SearchQuery& query, std::string_view name, std::string& scratch) {
  if (!is_ascii(name)) {
    scratch.clear();
    fold_append(name, scratch);
    name = scratch;
  }
  if (equal_folded(name, query.joined())) return MatchGroup::exact;
  const std::string& first = query.words().front();
  if (name.size() >= first.size() && equal_folded(name.substr(0, first.size()), first) &&
      !starts_with_mark(name.substr(first.size()))) {
    return MatchGroup::prefix;
  }
  return MatchGroup::other;
}

MatchGroup match_group(const SearchQuery& query, std::string_view name) {
  std::string scratch;
  return match_group(query, name, scratch);
}

SearchResult search(const Tree& tree, const SearchQuery& query, const SearchOptions& options) {
  SearchResult result;
  if (!tree.contains(options.under) || query.words().empty()) return result;
  const std::vector<tree::ChildRange> levels = subtree_levels(tree, options.under);
  std::size_t nodes = 0;
  for (const tree::ChildRange& level : levels) nodes += level.size();

  const std::size_t threads = thread_count(nodes, options.threads);
  std::vector<Part> parts;
  parts.reserve(threads);
  for (std::size_t i = 0; i < threads; ++i) parts.push_back(Part{TopKeys(options.limit)});
  const auto run = [&](std::size_t i) {
    search_part(tree, query, levels, nodes * i / threads, nodes * (i + 1) / threads, parts[i]);
  };
  {
    std::vector<std::jthread> workers;
    for (std::size_t i = 1; i < threads; ++i) workers.emplace_back(run, i);
    run(0);
  }

  std::vector<Key> keys;
  for (Part& part : parts) {
    result.total += part.total;
    keys.insert(keys.end(), part.top.keys().begin(), part.top.keys().end());
  }
  std::ranges::sort(keys, better);
  if (keys.size() > options.limit) keys.resize(options.limit);
  for (const Key& key : keys) result.items.emplace_back(key.id);
  return result;
}

}  // namespace maior::query
