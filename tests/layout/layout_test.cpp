#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "layout/candidates.h"
#include "layout/check.h"
#include "layout/edge_trees.h"
#include "layout/tree_dump.h"
#include "scan/scan.h"
#include "server/scan_tree.h"
#include "support/disk_tree.h"
#include "support/files.h"
#include "support/sample_tree.h"
#include "support/synthetic_tree.h"
#include "support/temp_dir.h"

namespace maior::layout {
namespace {

std::uint32_t scale() {
  const char* text = std::getenv("MAIOR_LAYOUT_SCALE");
  return text == nullptr ? 1 : static_cast<std::uint32_t>(std::stoul(text));
}

template <Layout L>
void check_tree(const std::string& name, const tree::Tree& tree) {
  INFO(L::kName << " on " << name << " (" << tree.size() << " nodes)");
  const L layout(tree);
  const Differences nodes = compare_nodes(layout, tree);
  INFO(nodes.text());
  CHECK(nodes.empty());
  const Differences queries = compare_queries(layout, tree, 17);
  INFO(queries.text());
  CHECK(queries.empty());
  const FieldBytes bytes = layout.bytes();
  CHECK(bytes.total() >= bytes.names);
}

TEMPLATE_TEST_CASE("a candidate equals the product tree on edge trees", "[layout]", Baseline,
                   AllocatedUnits, Sizes32, SizesDerived, TimesSame, TimesRuns, TimesVarint,
                   NamesFront, NamesDedup, NamesDict, NamesDictFront, DirsSplit, HotCold, Compact,
                   CompactDict, CompactDedup) {
  for (const NamedTree& named : edge_trees(scale())) {
    check_tree<TestType>(named.name, named.make());
  }
}

tree::Tree scanned(const test::DiskTree& disk) {
  auto result = scan(disk.root(), ScanOptions{.threads = 2, .file_mode = true});
  REQUIRE(result);
  return server::tree_from_scan(std::move(*result));
}

TEMPLATE_TEST_CASE("a candidate equals the product tree on disk presets", "[layout][disk]",
                   Baseline, SizesDerived, TimesRuns, NamesDictFront, DirsSplit, HotCold, Compact,
                   CompactDict, CompactDedup) {
  for (const std::string_view preset : {"shapes", "hostile-names", "times", "links", "deep"}) {
    const test::DiskTree disk(preset);
    check_tree<TestType>(std::string(preset), scanned(disk));
  }
}

// The stand-ins in queries.h must give what the product gives, or a candidate that matches them
// proves nothing.
TEST_CASE("the query copies on the product layout equal the product queries", "[layout]") {
  for (const NamedTree& named : edge_trees()) {
    INFO(named.name);
    const tree::Tree tree = named.make();
    const Baseline baseline(tree);
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
      const Differences found = compare_queries(baseline, tree, seed, 30);
      INFO(found.text());
      CHECK(found.empty());
    }
  }
}

TEST_CASE("the query copies see a changed tree", "[layout]") {
  // A tree that differs in one size must change some answer.
  const tree::Tree tree = test::synthetic_tree({.seed = 3, .nodes = 5000, .now = 1'800'000'000});
  const Baseline same(tree);
  CHECK(compare_queries(same, tree, 1).empty());
  const tree::Tree other = test::synthetic_tree({.seed = 4, .nodes = 5000, .now = 1'800'000'000});
  const Baseline wrong(other);
  CHECK_FALSE(compare_queries(wrong, tree, 1).empty());
  CHECK_FALSE(compare_nodes(wrong, tree).empty());
}

TEST_CASE("the product layout has no padding", "[layout]") {
  for (const NamedTree& named : edge_trees()) {
    INFO(named.name);
    CHECK(Baseline(named.make()).bytes().padding == 0);
  }
}

// Times rounded to a day, and sizes rounded up to 4 KiB without an escape: both lose data and
// must fail.
class DayTimes : public PlainTimes {
 public:
  explicit DayTimes(const tree::Tree& tree) : PlainTimes(tree) {}
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    const auto time = PlainTimes::modified(node);
    return time ? std::optional<UnixTime>(*time / kSecondsPerDay * kSecondsPerDay) : time;
  }
};

class BlockSizes : public PlainSizes {
 public:
  explicit BlockSizes(const tree::Tree& tree) : PlainSizes(tree) {}
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const {
    return (PlainSizes::allocated(node) + 4095) / 4096 * 4096;
  }
};

struct LossyTimes : Composite<PlainStructure, PlainSizes, DayTimes, PlainNames> {
  static constexpr std::string_view kName = "lossy-times";
  using Composite::Composite;
};

struct LossySizes : Composite<PlainStructure, BlockSizes, PlainTimes, PlainNames> {
  static constexpr std::string_view kName = "lossy-sizes";
  using Composite::Composite;
};

TEST_CASE("the edge trees reach the escapes", "[layout]") {
  CHECK(allocation_unit(odd_sizes()) == 1);
  CHECK(allocation_unit(wide_folder(1000)) == 4096);
  for (const std::uint32_t seed : {2, 4}) {
    const tree::Tree tree = mixed_tree(seed, 5000);
    CHECK(allocation_unit(tree) == 4096);
    std::size_t odd = 0;
    std::size_t wide = 0;
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
      odd += tree.allocated(NodeRef(i)) % 4096 != 0 ? 1 : 0;
      wide += tree.allocated(NodeRef(i)) / 4096 >= 0xffffffffULL ? 1 : 0;
    }
    CHECK(odd > 0);
    CHECK(wide > 0);
  }
}

TEST_CASE("a lossy candidate fails", "[layout]") {
  const tree::Tree times = odd_times();
  CHECK(compare_nodes(LossyTimes(times), times).count() > 0);
  const tree::Tree sizes = odd_sizes();
  CHECK(compare_nodes(LossySizes(sizes), sizes).count() > 0);
  const tree::Tree mixed = mixed_tree(2, 3000);
  CHECK(compare_queries(LossyTimes(mixed), mixed, 5).count() > 0);
  CHECK(compare_queries(LossySizes(mixed), mixed, 5).count() > 0);
}

TEST_CASE("a dump reads back equal", "[layout]") {
  const test::TempDir dir;
  for (const NamedTree& named : edge_trees()) {
    INFO(named.name);
    const Dump dump{.tree = named.make(), .scan_time = 1234, .time_limit = 5678};
    const std::filesystem::path file = dir.path() / (std::to_string(dump.tree.size()) + named.name);
    REQUIRE(write_dump(file, dump));
    CHECK(test::has_mode(file,
                         std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    const auto read = read_dump(file);
    REQUIRE(read);
    CHECK(read->scan_time == 1234);
    CHECK(read->time_limit == 5678);
    const Baseline copy(read->tree);
    const Differences found = compare_nodes(copy, dump.tree);
    INFO(found.text());
    CHECK(found.empty());
    CHECK_FALSE(write_dump(file, dump));
  }
}

TEST_CASE("a damaged dump is refused", "[layout]") {
  const test::TempDir dir;
  const std::filesystem::path file = dir.path() / "t";
  REQUIRE(write_dump(file, {.tree = test::sample_tree()}));
  const auto size = std::filesystem::file_size(file);
  {
    std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
    stream.seekg(static_cast<std::streamoff>(size / 2));
    const char byte = static_cast<char>(stream.get());
    stream.seekp(static_cast<std::streamoff>(size / 2));
    stream.put(static_cast<char>(byte ^ 0x5a));
  }
  CHECK_FALSE(read_dump(file));
  std::filesystem::resize_file(file, size - 3);
  CHECK_FALSE(read_dump(file));
  CHECK_FALSE(read_dump(dir.path() / "missing"));
}

}  // namespace
}  // namespace maior::layout
