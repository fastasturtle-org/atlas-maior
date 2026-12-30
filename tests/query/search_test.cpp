#include "query/search.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "support/sample_tree.h"
#include "tree/builder.h"

namespace maior::query {
namespace {

using tree::kRoot;
using tree::NodeRef;
using tree::Tree;

std::vector<std::string> names(const Tree& tree, const SearchResult& result) {
  std::vector<std::string> out;
  for (const NodeRef node : result.items) out.emplace_back(tree.name(node));
  return out;
}

std::vector<std::string> found(const Tree& tree, std::string_view text,
                               const SearchOptions& options = {}) {
  return names(tree, search(tree, SearchQuery(text), options));
}

Tree flat_tree(std::initializer_list<std::string_view> files) {
  tree::TreeBuilder builder("/r");
  std::uint64_t size = 1;
  for (const std::string_view name : files) builder.add_file(kRoot, name, size++, 1);
  return std::move(builder).build();
}

TEST_CASE("a query is split at spaces and folded to lower case") {
  const SearchQuery query("  Foo   BAR.txt ");
  CHECK(query.words() == std::vector<std::string>{"foo", "bar.txt"});
  CHECK(query.joined() == "foo bar.txt");
  CHECK(query.characters() == 11);
  CHECK(SearchQuery("   ").words().empty());
  CHECK(SearchQuery("été").characters() == 3);
  CHECK(SearchQuery("\u00C9t\u00C9").joined() == "e\u0301te\u0301");
  CHECK(SearchQuery("\u0418\u0419").joined() == "\u0438\u0438\u0306");
}

TEST_CASE("ASCII letters match in any case, every word must occur") {
  const Tree tree = flat_tree({"Report-2026.PDF", "report.txt", "2026 notes"});
  CHECK(found(tree, "rep 2026") == std::vector<std::string>{"Report-2026.PDF"});
  CHECK(found(tree, "REPORT").size() == 2);
  CHECK(found(tree, "2026 rep") == std::vector<std::string>{"Report-2026.PDF"});
  CHECK(found(tree, "notes 2026") == std::vector<std::string>{"2026 notes"});
}

TEST_CASE("Latin-1 letters ignore case") {
  const Tree tree = flat_tree({"Été.txt", "été.txt", "ete.txt"});
  CHECK(found(tree, "été").size() == 2);
  CHECK(found(tree, "ÉTÉ").size() == 2);
  CHECK(found(tree, "Ét").size() == 2);
}

TEST_CASE("Cyrillic ignores case in both directions") {
  const Tree tree = flat_tree({"Привет.txt", "ПРИВЕТ мир", "привет", "hello"});
  CHECK(found(tree, "привет").size() == 3);
  CHECK(found(tree, "ПРИВЕТ").size() == 3);
  CHECK(found(tree, "При").size() == 3);
  CHECK(found(tree, "ив миР") == std::vector<std::string>{"ПРИВЕТ мир"});
  CHECK(found(tree, "т.TXT") == std::vector<std::string>{"Привет.txt"});
}

TEST_CASE("Greek ignores case, final sigma too") {
  const Tree tree = flat_tree({"ΟΔΥΣΣΕΑΣ.txt", "αβγ", "ΑΒΓ δ"});
  CHECK(found(tree, "οδυσσεας").size() == 1);
  CHECK(found(tree, "οδυσσεασ").size() == 1);
  CHECK(found(tree, "ΑΒΓ").size() == 2);
  CHECK(found(tree, "αβΓ").size() == 2);
}

// The same letter as one composed character and as a letter with a combining mark.
const std::vector<std::pair<std::string, std::string>> kLetters = {
    {"й", "й"},  // й
    {"ё", "ё"},  // ё
    {"é", "é"},  // é
    {"ü", "ü"},  // ü
    {"Й", "Й"},  // Й
    {"É", "É"},  // É
};

TEST_CASE("composed and decomposed letters match each other in both directions") {
  for (const auto& [composed, decomposed] : kLetters) {
    CAPTURE(composed, decomposed);
    const Tree composed_tree = flat_tree({"x" + composed + "y.txt"});
    const Tree decomposed_tree = flat_tree({"x" + decomposed + "y.txt"});
    for (const std::string& query :
         {composed, decomposed, "x" + composed, "x" + decomposed + "y"}) {
      CHECK(search(composed_tree, SearchQuery(query)).total == 1);
      CHECK(search(decomposed_tree, SearchQuery(query)).total == 1);
    }
  }
  const Tree tree = flat_tree({"Й солнце", "café", "café"});
  CHECK(found(tree, "й СОЛ").size() == 1);
  CHECK(found(tree, "CAFÉ").size() == 2);
  CHECK(found(tree, "CAFÉ").size() == 2);
}

TEST_CASE("a letter is not found inside a letter with a mark") {
  const Tree tree = flat_tree({"café", "cafe.txt", "й", "и", "ёж", "еж"});
  CHECK(found(tree, "cafe") == std::vector<std::string>{"cafe.txt"});
  CHECK(found(tree, "caf").size() == 2);
  CHECK(found(tree, "и").size() == 1);
  CHECK(found(tree, "еж") == std::vector<std::string>{"еж"});
  CHECK(found(tree, "ёж") == std::vector<std::string>{"ёж"});
  CHECK(SearchQuery("й").matches("й"));
  CHECK_FALSE(SearchQuery("и").matches("й"));
}

TEST_CASE("words of ASCII and Cyrillic in one query") {
  const Tree tree = flat_tree({"Отчёт Report 2026.pdf", "Report 2026.pdf", "отчёт.txt", "Отчет"});
  CHECK(found(tree, "report отчёт") == std::vector<std::string>{"Отчёт Report 2026.pdf"});
  CHECK(found(tree, "2026 ОТЧЁТ").size() == 1);
  CHECK(found(tree, "отчет") == std::vector<std::string>{"Отчет"});
  CHECK(found(tree, "отчет report").empty());
  CHECK(found(tree, "report 2026").size() == 2);
}

TEST_CASE("a name that is not valid UTF-8 does not break the search") {
  const Tree tree =
      flat_tree({std::string_view("bad\xFF"
                                  "name",
                                  8),
                 std::string_view("cut\xC3", 4), std::string_view("\xD0", 1), "\xD0\xA2\xD0 end",
                 "\xE2\x82\xD0\x9F", "\x80\x80\x80\x80\x80\x80\x80\x80\x80 x", "plain"});
  CHECK(found(tree, "bad").size() == 1);
  CHECK(found(tree, "name").size() == 1);
  CHECK(found(tree, "bad\xFF").size() == 1);
  CHECK(found(tree, "cut").size() == 1);
  CHECK(found(tree, "ut\xC3").size() == 1);
  CHECK(found(tree, "\xD0\xA2\xD0").size() == 1);
  CHECK(found(tree, "п").size() == 1);
  CHECK(found(tree, "\xFF\xFF").empty());
  CHECK(found(tree, "plain").size() == 1);
  CHECK(SearchQuery("\xC3").matches("\xC3"));
  CHECK(SearchQuery("\xC3\xC3")
            .matches("\xC3"
                     "x") == false);
  CHECK(match_group(SearchQuery("cut\xC3"), "cut\xC3") == MatchGroup::exact);
}

TEST_CASE("exact, prefix and rest use the folded names") {
  tree::TreeBuilder builder("/r");
  builder.add_file(kRoot, "Кэш", 1, 1);
  builder.add_file(kRoot, "кэш-файл", 2, 2);
  builder.add_file(kRoot, "Мой кэш", 900, 900);
  builder.add_file(kRoot, "кй кэш", 800, 800);
  const Tree tree = std::move(builder).build();
  CHECK(found(tree, "кэш") == std::vector<std::string>{"Кэш", "кэш-файл", "Мой кэш", "кй кэш"});
  CHECK(match_group(SearchQuery("кэш"), "КЭШ") == MatchGroup::exact);
  CHECK(match_group(SearchQuery("й кэш"), "Й КЭШ") == MatchGroup::exact);
  CHECK(match_group(SearchQuery("ёлка"), "Ёлка-2") == MatchGroup::prefix);
  CHECK(match_group(SearchQuery("е"), "Ёлка") == MatchGroup::other);
  CHECK(match_group(SearchQuery("ел"), "Елка") == MatchGroup::prefix);
  CHECK(match_group(SearchQuery("café"), "CAFÉ") == MatchGroup::exact);
  CHECK(match_group(SearchQuery("cafe"), "Café") == MatchGroup::other);
}

TEST_CASE("no match gives nothing") {
  const Tree tree = test::sample_tree();
  const SearchResult result = search(tree, SearchQuery("nothing"));
  CHECK(result.items.empty());
  CHECK(result.total == 0);
  CHECK(search(tree, SearchQuery("  ")).total == 0);
}

TEST_CASE("the root is never a result") {
  const Tree tree = test::sample_tree();
  CHECK(found(tree, "/r").empty());
  CHECK(found(tree, "r").empty());
}

TEST_CASE("exact names, then names that start with the first word, then the rest") {
  tree::TreeBuilder builder("/r");
  const NodeRef deep = builder.add_dir(kRoot, "deep");
  builder.add_file(deep, "Cache", 1000, 1);
  builder.add_dir(builder.add_dir(kRoot, "caches"), "x", 10'000'000);
  builder.add_dir(builder.add_dir(kRoot, "my-cache"), "x", 50'000'000);
  builder.add_file(kRoot, "cache-small", 5, 5);
  builder.add_file(kRoot, "old cache", 7, 7);
  const Tree tree = std::move(builder).build();
  CHECK(found(tree, "cache") ==
        std::vector<std::string>{"Cache", "caches", "cache-small", "my-cache", "old cache"});
  CHECK(found(tree, "cache old") == std::vector<std::string>{"old cache"});
  CHECK(found(tree, "old  cache") == std::vector<std::string>{"old cache"});
  CHECK(match_group(SearchQuery("old cache"), "Old Cache") == MatchGroup::exact);
  CHECK(match_group(SearchQuery("old cache"), "old-cache") == MatchGroup::prefix);
  CHECK(match_group(SearchQuery("cache old"), "old cache") == MatchGroup::other);
}

TEST_CASE("equal sizes come in id order") {
  tree::TreeBuilder builder("/r");
  for (int i = 0; i < 5; ++i) builder.add_file(kRoot, "same" + std::to_string(i), 10, 10);
  const Tree tree = std::move(builder).build();
  const SearchResult result = search(tree, SearchQuery("same"));
  REQUIRE(result.items.size() == 5);
  CHECK(std::ranges::is_sorted(result.items));
}

// All matches, sorted the slow way.
std::vector<NodeRef> reference(const Tree& tree, const SearchQuery& query, NodeRef under) {
  std::vector<NodeRef> all;
  for (tree::ChildRange level = tree.children(under); !level.empty();
       level = tree.next_level(level)) {
    for (const NodeRef node : level) {
      if (query.matches(tree.name(node))) all.push_back(node);
    }
  }
  std::ranges::sort(all, [&](NodeRef a, NodeRef b) {
    const auto group_a = match_group(query, tree.name(a));
    const auto group_b = match_group(query, tree.name(b));
    if (group_a != group_b) return group_a < group_b;
    if (tree.allocated(a) != tree.allocated(b)) return tree.allocated(a) > tree.allocated(b);
    return a < b;
  });
  return all;
}

TEST_CASE("the limit keeps the best and total counts all") {
  const Tree tree = test::random_tree(3, 20000);
  const SearchQuery query("f1");
  const std::vector<NodeRef> all = reference(tree, query, kRoot);
  REQUIRE(all.size() > 300);
  for (const std::size_t threads : {1, 3, 8}) {
    const SearchResult result = search(tree, query, {.limit = 10, .threads = threads});
    CHECK(result.total == all.size());
    CHECK(result.items == std::vector<NodeRef>(all.begin(), all.begin() + 10));
  }
  const SearchResult none = search(tree, query, {.limit = 0});
  CHECK(none.items.empty());
  CHECK(none.total == all.size());
  const SearchResult every = search(tree, query, {.limit = all.size() + 5, .threads = 4});
  CHECK(every.items == all);
}

TEST_CASE("threads agree on names that are not ASCII") {
  const std::vector<std::string> pieces = {
      "\u041A\u044D\u0448", "caf\u00E9", "cafe\u0301", "\u0439", "\u0418\u0306", "plain", "\xFF",
      "\u0391\u03C2",       "x"};
  tree::TreeBuilder builder("/r");
  for (int i = 0; i < 6000; ++i) {
    std::string name;
    for (int part = 0; part < 3; ++part)
      name += pieces[static_cast<std::size_t>(i * (part + 3) + part) % pieces.size()];
    builder.add_file(kRoot, name + std::to_string(i), static_cast<std::uint64_t>(i % 17 + 1), 1);
  }
  const Tree tree = std::move(builder).build();
  for (const std::string_view text :
       {"\u043A\u044D\u0448 \u0439", "CAF\u00C9", "\u03B1\u03C3", "pla"}) {
    const SearchQuery query(text);
    const std::vector<NodeRef> all = reference(tree, query, kRoot);
    REQUIRE_FALSE(all.empty());
    for (const std::size_t threads : {1, 3, 8}) {
      const SearchResult result = search(tree, query, {.limit = 100000, .threads = threads});
      CHECK(result.total == all.size());
      CHECK(result.items == all);
    }
  }
}

TEST_CASE("under limits the search to a subtree") {
  tree::TreeBuilder builder("/r");
  const NodeRef a = builder.add_dir(kRoot, "a");
  const NodeRef b = builder.add_dir(kRoot, "b");
  builder.add_file(a, "x.txt", 10, 10);
  builder.add_file(b, "x.txt", 20, 20);
  builder.add_file(builder.add_dir(a, "sub"), "x.txt.bak", 5, 5);
  const Tree tree = std::move(builder).build();
  const NodeRef built_a = test::find_child(tree, kRoot, "a");
  const SearchResult result = search(tree, SearchQuery("x.txt"), {.under = built_a});
  CHECK(result.total == 2);
  REQUIRE(result.items.size() == 2);
  CHECK(tree.parent(result.items[0]) == built_a);
  CHECK(tree.name(result.items[1]) == "x.txt.bak");
  CHECK(found(tree, "a", {.under = built_a}) == std::vector<std::string>{"x.txt.bak"});
  CHECK(search(tree, SearchQuery("x"), {.under = NodeRef(999)}).total == 0);

  const Tree big = test::random_tree(5, 5000);
  for (const NodeRef dir : big.children(kRoot)) {
    if (!big.is_dir(dir)) continue;
    const SearchQuery query("f");
    CHECK(search(big, query, {.limit = 10000, .under = dir, .threads = 3}).items ==
          reference(big, query, dir));
  }
}

TEST_CASE("a deleted subtree is not found") {
  tree::TreeBuilder builder("/r");
  const NodeRef old = builder.add_dir(kRoot, "old");
  builder.add_file(old, "match.txt", 10, 10);
  builder.add_file(kRoot, "keep.txt", 10, 10);
  const Tree tree = std::move(builder).build();
  REQUIRE(search(tree, SearchQuery("match")).total == 1);
  const tree::Pruned pruned = tree::without_subtree(tree, test::find_child(tree, kRoot, "old"));
  CHECK(search(pruned.tree, SearchQuery("match")).total == 0);
  CHECK(search(pruned.tree, SearchQuery("old")).total == 0);
  CHECK(found(pruned.tree, "keep") == std::vector<std::string>{"keep.txt"});
}

}  // namespace
}  // namespace maior::query
