#include "removal/delete_set.h"

#include <catch2/catch_test_macros.hpp>
#include <format>
#include <string>
#include <vector>

namespace maior::removal {
namespace {

std::vector<std::string> paths(const DeleteSet& set) {
  std::vector<std::string> out;
  for (const SetMember& member : set.members()) out.push_back(member.path);
  return out;
}

std::vector<std::string> kept(const DeleteSet& set, std::string_view member) {
  std::vector<std::string> out;
  for (const SetMember& m : set.members()) {
    if (m.path != member) continue;
    for (const KeptPlace& k : m.kept) out.push_back(k.path);
  }
  return out;
}

TEST_CASE("inside means below a whole name") {
#if defined(_WIN32)
  CHECK(is_inside("D:/work/out", "D:/"));
  CHECK_FALSE(is_inside("C:/work/out", "D:/"));
  CHECK_FALSE(is_inside("D:/", "D:/"));
#endif
  CHECK(is_inside("/r/a/b", "/r/a"));
  CHECK_FALSE(is_inside("/r/a", "/r/a"));
  CHECK_FALSE(is_inside("/r/ab", "/r/a"));
  CHECK_FALSE(is_inside("/r", "/r/a"));
  CHECK(is_inside("/r", "/"));
  CHECK_FALSE(is_inside("/", "/"));
}

TEST_CASE("a place is added once") {
  DeleteSet set;
  CHECK(set.add("/r/a").change == SetChange::added);
  CHECK(set.add("/r/a").change == SetChange::present);
  CHECK(set.add("/r/ab").change == SetChange::added);
  CHECK(paths(set) == std::vector<std::string>{"/r/a", "/r/ab"});
  CHECK(set.entries() == 2);
}

TEST_CASE("a drive review belongs to one mark and never moves to a child or parent") {
  const os::DriveReview review{.identity = {17, 91},
                               .creation_ticks = 123456,
                               .account_sid = "S-1-5-21-1-2-3-101",
                               .owner_sid = "S-1-5-32-544"};
  DeleteSet set;
  REQUIRE(set.add("R:/Project/build").change == SetChange::added);
  REQUIRE(set.keep("R:/Project/build/keep"));
  CHECK(set.add("R:/Project", review).absorbed == 1);
  CHECK(set.add("R:/Project").change == SetChange::present);
  CHECK(set.add("R:/Project/other").change == SetChange::inside);
  auto different = review;
  ++different.creation_ticks;
  CHECK(set.add("R:/Project", different).change == SetChange::present);
  REQUIRE(set.members().size() == 1);
  CHECK(set.members().front().drive_review == review);
  CHECK(kept(set, "R:/Project") == std::vector<std::string>{"R:/Project/build/keep"});
  const auto saved = set.members();
  REQUIRE(set.remove(saved.front().entry));
  set.add("R:/Project");
  CHECK_FALSE(set.members().front().drive_review);
  set.restore(saved);
  CHECK(set.members().front().drive_review == review);
  CHECK(set.forget("R:/Project"));
  CHECK(set.empty());
}

TEST_CASE("a place inside a member is not added") {
  DeleteSet set;
  REQUIRE(set.add("/r/a").change == SetChange::added);
  const SetEdit edit = set.add("/r/a/b/c");
  CHECK(edit.change == SetChange::inside);
  CHECK(paths(set) == std::vector<std::string>{"/r/a"});
  CHECK(set.holder("/r/a/b/c")->path == "/r/a");
  CHECK(set.holder("/r/a") == nullptr);
}

TEST_CASE("a folder takes the place of the members inside it, and keeps their kept items") {
  DeleteSet set;
  REQUIRE(set.add("/r/t/a/b").change == SetChange::added);
  REQUIRE(set.add("/r/t/c").change == SetChange::added);
  REQUIRE(set.add("/r/u").change == SetChange::added);
  REQUIRE(set.keep("/r/t/a/b/x"));
  const SetEdit edit = set.add("/r/t");
  CHECK(edit.change == SetChange::added);
  CHECK(edit.absorbed == 2);
  CHECK(paths(set) == std::vector<std::string>{"/r/u", "/r/t"});
  CHECK(kept(set, "/r/t") == std::vector<std::string>{"/r/t/a/b/x"});
}

TEST_CASE("only an item strictly inside a member can be kept") {
  DeleteSet set;
  REQUIRE(set.add("/r/t").change == SetChange::added);
  CHECK_FALSE(set.keep("/r/t"));
  CHECK_FALSE(set.keep("/r/u/x"));
  const auto edit = set.keep("/r/t/a/b");
  REQUIRE(edit);
  CHECK(edit->change == SetChange::added);
  CHECK(set.keep("/r/t/a/b")->change == SetChange::present);
  CHECK(set.keep("/r/t/a/b/c")->change == SetChange::inside);
  CHECK(kept(set, "/r/t") == std::vector<std::string>{"/r/t/a/b"});
}

TEST_CASE("a keep above kept items takes their place") {
  DeleteSet set;
  REQUIRE(set.add("/r/t").change == SetChange::added);
  REQUIRE(set.keep("/r/t/a/b"));
  REQUIRE(set.keep("/r/t/a/c"));
  REQUIRE(set.keep("/r/t/d"));
  const auto edit = set.keep("/r/t/a");
  REQUIRE(edit);
  CHECK(edit->absorbed == 2);
  CHECK(kept(set, "/r/t") == std::vector<std::string>{"/r/t/d", "/r/t/a"});
}

TEST_CASE("entries are removed by number, with their kept items") {
  DeleteSet set;
  REQUIRE(set.add("/r/t").change == SetChange::added);
  REQUIRE(set.add("/r/u").change == SetChange::added);
  REQUIRE(set.keep("/r/t/k"));
  const std::uint64_t t = set.members()[0].entry;
  const std::uint64_t k = set.members()[0].kept[0].entry;
  CHECK(set.unkeep(k));
  CHECK_FALSE(set.unkeep(k));
  CHECK(kept(set, "/r/t").empty());
  REQUIRE(set.keep("/r/t/k"));
  CHECK(set.remove(t));
  CHECK_FALSE(set.remove(t));
  CHECK(paths(set) == std::vector<std::string>{"/r/u"});
  CHECK(set.entries() == 1);
  set.clear();
  CHECK(set.empty());
}

TEST_CASE("a member mask follows entry numbers, including gaps and restored order") {
  DeleteSet set;
  set.restore({{.entry = 65, .path = "/r/f"},
               {.entry = 12, .path = "/r/b", .kept = {{.entry = 13, .path = "/r/b/keep"}}},
               {.entry = 50, .path = "/r/e"},
               {.entry = 2, .path = "/r/a"},
               {.entry = 41, .path = "/r/c"}});
  CHECK_FALSE(set.remove_selected(MemberMask{{true, true, true, true}}));
  CHECK(set.members().size() == 5);
  CHECK(set.remove_selected(MemberMask{{true, false, false, true, true}}) == 3);
  CHECK(paths(set) == std::vector<std::string>{"/r/b", "/r/c"});
  CHECK(kept(set, "/r/b") == std::vector<std::string>{"/r/b/keep"});
  const std::vector<std::uint64_t> entries{41, 13, 41};
  CHECK(set.remove_selected(entries) == 1);
  CHECK(paths(set) == std::vector<std::string>{"/r/b"});
  CHECK(kept(set, "/r/b") == std::vector<std::string>{"/r/b/keep"});
}

TEST_CASE("entry numbers are not used twice") {
  DeleteSet set;
  REQUIRE(set.add("/a").change == SetChange::added);
  const std::uint64_t first = set.members()[0].entry;
  REQUIRE(set.remove(first));
  REQUIRE(set.add("/a").change == SetChange::added);
  CHECK(set.members()[0].entry != first);
}

TEST_CASE("forget drops what is at or inside a path") {
  DeleteSet set;
  REQUIRE(set.add("/r/t").change == SetChange::added);
  REQUIRE(set.add("/r/u/v").change == SetChange::added);
  REQUIRE(set.keep("/r/t/a/k"));
  REQUIRE(set.keep("/r/t/b"));
  CHECK(set.forget("/r/t/a"));
  CHECK(kept(set, "/r/t") == std::vector<std::string>{"/r/t/b"});
  CHECK(set.forget("/r/u"));
  CHECK(paths(set) == std::vector<std::string>{"/r/t"});
  CHECK_FALSE(set.forget("/r/x"));
}

TEST_CASE("the set has a limit") {
  DeleteSet set;
  for (std::size_t i = 0; i < kMaxSetEntries; ++i) {
    REQUIRE(set.add(std::format("/r/{}", i)).change == SetChange::added);
  }
  CHECK(set.add("/r/more").change == SetChange::full);
  CHECK(set.keep("/r/1/k")->change == SetChange::full);
  // Taking the place of members never makes the set larger.
  CHECK(set.add("/r").change == SetChange::added);
  CHECK(set.entries() == 1);
}

}  // namespace
}  // namespace maior::removal
