#include <catch2/catch_test_macros.hpp>
#include <memory_resource>
#include <stdexcept>
#include <stop_token>
#include <utility>

#include "support/counting_memory.h"
#include "support/sample_tree.h"
#include "tree/builder.h"
#include "tree/tree.h"

namespace maior::tree {
namespace {

using test::find_child;

Tree attach(const Tree& base, NodeRef node, const Tree& subtree) {
  return with_mount(base, node, subtree, std::pmr::get_default_resource(), {});
}

void compare_trees(const Tree& actual, const Tree& expected) {
  REQUIRE(actual.size() == expected.size());
  for (std::uint32_t i = 0; i < actual.size(); ++i) {
    const NodeRef node(i);
    INFO(expected.path(node));
    REQUIRE(actual.name(node) == expected.name(node));
    CHECK(actual.parent(node) == expected.parent(node));
    CHECK(actual.child_count(node) == expected.child_count(node));
    CHECK(actual.kind(node) == expected.kind(node));
    CHECK(actual.allocated(node) == expected.allocated(node));
    CHECK(actual.logical(node) == expected.logical(node));
    CHECK(actual.files(node) == expected.files(node));
    CHECK(actual.dirs(node) == expected.dirs(node));
    CHECK(actual.created(node) == expected.created(node));
    CHECK(actual.modified(node) == expected.modified(node));
    CHECK(actual.folder_identity(node) == expected.folder_identity(node));
    CHECK(actual.has_hard_links(node) == expected.has_hard_links(node));
  }
}

TEST_CASE("a mounted tree matches a single walk with the same folders and file times") {
  constexpr std::uint64_t big = std::uint64_t{1} << 36;
  const auto fill = [](TreeBuilder& b, NodeRef root) {
    b.record_folder(root, {2, 20});
    b.set_times(root, {.created = 40, .modified = 900});
    const auto nested = b.add_dir(root, "nested", 16, {.created = 5, .modified = 999});
    b.record_folder(nested, {2, 21});
    b.add_file(nested, "file", big, big + 32, {.created = 10, .modified = 120});
    b.add_file(root, "small", 16, 8);
    b.add_dir(root, "another mount", 0, {.modified = 800});
  };
  const auto build = [&](bool entered) {
    TreeBuilder b("/r", 9);
    b.record_folder(kRoot, {1, 10});
    const auto dir = b.add_dir(kRoot, "dir", 32, {.created = 5, .modified = 501});
    b.record_folder(dir, {1, 11});
    b.add_dir(kRoot, "skipped", 0, {.created = 3, .modified = 333});
    b.add_file(kRoot, "first", big, 5, {.modified = 222});
    b.add_file(dir, "unknown", 16, 11);
    const auto target = b.add_dir(dir, "mnt", entered ? 12 : 0, {.modified = 502});
    if (entered) fill(b, target);
    return std::move(b).build();
  };
  const Tree base = build(false);
  const auto dir = find_child(base, kRoot, "dir");
  const auto mount = find_child(base, dir, "mnt");
  TreeBuilder b("/r/dir/mnt", 12);
  fill(b, kRoot);
  const auto subtree = std::move(b).build();
  test::CountingMemory memory;
  {
    const auto result = with_mount(base, mount, subtree, &memory, {});
    compare_trees(result, build(true));
    CHECK(result.path(*result.children(kRoot).begin()) == "/r/dir");
    CHECK(base.allocated(mount) == 0);
    CHECK(subtree.name(kRoot) == "/r/dir/mnt");
#if !defined(_MSC_VER) || _ITERATOR_DEBUG_LEVEL == 0
    CHECK(memory.bytes() == result.memory_bytes());
#endif
  }
  CHECK(memory.blocks() == 0);
}

TEST_CASE("mounts preserve a directory's own time until a file supplies one") {
  TreeBuilder b("/", 12);
  b.set_times(kRoot, {.modified = 400});
  b.add_dir(kRoot, "volume", 7, {.created = 20});
  const auto base = std::move(b).build();
  const auto mount = find_child(base, kRoot, "volume");
  for (const auto time : {kNoTime, 900u, 32u}) {
    TreeBuilder incoming("/volume", 6);
    incoming.set_time_limit(800);
    incoming.set_times(kRoot, {.modified = 700});
    incoming.add_file(kRoot, "entry", 4, 2, {.modified = time});
    const auto result = attach(base, mount, std::move(incoming).build());
    CHECK(result.modified(kRoot) == (time == 32 ? 32u : 400u));
    CHECK(result.allocated(kRoot) == 22);
    CHECK(result.logical(kRoot) == 2);
    CHECK_FALSE(result.created(find_child(result, kRoot, "volume")));
  }
}

TEST_CASE("an empty mounted volume has its own identity and a deterministic position") {
  TreeBuilder b("/r", 10);
  b.record_folder(b.add_dir(kRoot, "z", 8), {1, 12});
  b.record_folder(b.add_dir(kRoot, "a"), {1, 13});
  const auto base = std::move(b).build();
  TreeBuilder incoming("/r/a", 8);
  incoming.record_folder(kRoot, {7, 11});
  const auto next = attach(base, find_child(base, kRoot, "a"), std::move(incoming).build());
  REQUIRE(next.size() == 3);
  CHECK(next.name(NodeRef(1)) == "a");
  CHECK(next.folder_identity(NodeRef(1)) == os::FileIdentity{7, 11});
  CHECK(next.folder_identity(NodeRef(2)) == os::FileIdentity{1, 12});
  CHECK(next.dirs(kRoot) == 2);
  CHECK(next.allocated(kRoot) == 26);
}

TEST_CASE("a hard link spanning two scans counts only at the first path by component") {
  TreeBuilder b("/r", 1);
  b.add_dir(kRoot, "a");
  b.record_hard_link(b.add_file(kRoot, "a.bin", 4096, 3000), {2, 7}, 3000);
  b.record_hard_link(b.add_file(kRoot, "0", 0, 5000), {2, 8}, 5000);
  b.record_hard_link(b.add_file(kRoot, "other volume", 32, 16), {1, 7}, 16);
  const auto base = std::move(b).build();
  TreeBuilder scan("/r/a", 2);
  const auto nested = scan.add_dir(kRoot, "z", 3);
  scan.record_hard_link(scan.add_file(kRoot, "one", 4096, 3000), {2, 7}, 3000);
  scan.record_hard_link(scan.add_file(nested, "two", 0, 5000), {2, 8}, 5000);
  scan.record_hard_link(scan.add_file(nested, "alias", 0, 0), {2, 7}, 3000);
  const auto tree = attach(base, find_child(base, kRoot, "a"), std::move(scan).build());
  const auto mounted = find_child(tree, kRoot, "a");
  const auto z = find_child(tree, mounted, "z");
  const auto losing = find_child(tree, kRoot, "a.bin");
  const auto alias = find_child(tree, z, "two");
  CHECK(tree.allocated(kRoot) == 4134);
  CHECK(tree.logical(kRoot) == 8016);
  CHECK(tree.files(kRoot) == 6);
  CHECK(tree.dirs(kRoot) == 2);
  CHECK(tree.allocated(mounted) == 4101);
  CHECK(tree.logical(mounted) == 3000);
  CHECK(tree.allocated(losing) == 0);
  CHECK(tree.logical(losing) == 0);
  CHECK(tree.allocated(find_child(tree, mounted, "one")) == 4096);
  CHECK(tree.allocated(find_child(tree, kRoot, "other volume")) == 32);
  CHECK(tree.logical(alias) == 0);
  REQUIRE(tree.hard_link(alias));
  CHECK(tree.hard_link(alias)->logical == 5000);
  CHECK(tree.has_hard_links(z));
  CHECK(tree.has_hard_links(mounted));
  CHECK(tree.has_hard_links(kRoot));
  const auto cut = without_subtree(tree, mounted);
  REQUIRE(cut.split_hard_links);
  CHECK(cut.tree.allocated(find_child(cut.tree, kRoot, "a.bin")) == 4096);
  CHECK(cut.tree.logical(kRoot) == 8016);
}

TEST_CASE("mounts can be added in sequence and move a charge to an earlier path") {
  TreeBuilder root("/");
  const auto branch = root.add_dir(kRoot, "media", 6);
  root.record_folder(branch, {1, 21});
  root.add_dir(branch, "z");
  root.add_dir(branch, "a");
  Tree tree = std::move(root).build();

  for (const auto& [name, id] : {std::pair{"z", 32u}, std::pair{"a", 33u}}) {
    const auto media = find_child(tree, kRoot, "media");
    const auto mount = find_child(tree, media, name);
    TreeBuilder part(tree.path(mount), 7);
    part.record_folder(kRoot, {2, id});
    part.record_hard_link(part.add_file(kRoot, "payload", 8192, 0), {2, 80}, 0);
    tree = attach(tree, mount, std::move(part).build());
  }

  const auto media = find_child(tree, kRoot, "media");
  const auto a = find_child(tree, media, "a");
  const auto z = find_child(tree, media, "z");
  CHECK(tree.allocated(kRoot) == 8212);
  CHECK(tree.allocated(a) == 8199);
  CHECK(tree.allocated(z) == 7);
  CHECK(tree.files(kRoot) == 2);
  CHECK(tree.folder_identity(media) == os::FileIdentity{1, 21});
  CHECK(tree.folder_identity(z) == os::FileIdentity{2, 32});
  CHECK(tree.folder_identity(a) == os::FileIdentity{2, 33});
  CHECK(tree.has_hard_links(media));
  CHECK(tree.has_hard_links(z));
  const auto gone = without_subtree(tree, a);
  CHECK(gone.split_hard_links);
  CHECK(gone.tree.allocated(kRoot) == 8205);
}

TEST_CASE("mount totals saturate without wrapping") {
  TreeBuilder root("/r");
  root.add_dir(kRoot, "mnt");
  root.add_file(kRoot, "big", UINT64_MAX - 100, UINT64_MAX - 1);
  const auto base = std::move(root).build();
  TreeBuilder incoming("/r/mnt");
  incoming.add_file(kRoot, "more", 1024, 17);
  const auto tree = attach(base, find_child(base, kRoot, "mnt"), std::move(incoming).build());
  CHECK(tree.allocated(kRoot) == UINT64_MAX);
  CHECK(tree.logical(kRoot) == UINT64_MAX);
  CHECK(tree.files(kRoot) == 2);
}

class CancelOnAllocation final : public std::pmr::memory_resource {
 public:
  std::stop_source stop;
  test::CountingMemory counts;

 private:
  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    stop.request_stop();
    return counts.allocate(bytes, alignment);
  }
  void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
    counts.deallocate(p, bytes, alignment);
  }
  bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
    return this == &other;
  }
};

TEST_CASE("cancelling a mount while it is being built releases the scratch memory") {
  TreeBuilder b("/");
  b.add_dir(kRoot, "random");
  const auto base = std::move(b).build();
  const auto subtree = test::random_tree(42, 500);
  CancelOnAllocation memory;
  const auto mount = find_child(base, kRoot, "random");
  CHECK(with_mount(base, mount, subtree, &memory, memory.stop.get_token()).empty());
  CHECK(memory.stop.stop_requested());
  CHECK(memory.counts.blocks() == 0);
  const auto merged = attach(base, mount, subtree);
  REQUIRE(merged.size() == subtree.size() + 1);
  for (std::uint32_t i = 0; i < subtree.size(); ++i) {
    CHECK(merged.path(NodeRef(i + 1)) == subtree.path(NodeRef(i)));
  }
}

TEST_CASE("mounting rejects an invalid target or mismatched root and leaves inputs reusable") {
  const auto base = test::sample_tree();
  const auto a = find_child(base, kRoot, "a");
  const auto mount = find_child(base, a, "empty");
  TreeBuilder incoming("/r/a/empty");
  incoming.set_times(kRoot, {.created = 40, .modified = 700});
  const auto subtree = std::move(incoming).build();
  for (const auto node : {kRoot, kNoNode, NodeRef(42), a, find_child(base, a, "x")}) {
    CHECK_THROWS_AS(attach(base, node, subtree), std::invalid_argument);
  }
  CHECK_THROWS_AS(attach(base, mount, Tree{}), std::invalid_argument);
  CHECK_THROWS_AS(attach(base, mount, TreeBuilder("/wrong/empty").build()), std::invalid_argument);

  test::FailingMemory memory;
  std::stop_source cancelled;
  cancelled.request_stop();
  CHECK(with_mount(base, mount, subtree, &memory, cancelled.get_token()).empty());
  CHECK_THROWS_AS(with_mount(base, mount, subtree, &memory, {}), std::bad_alloc);
  compare_trees(attach(base, mount, subtree), base);
}

}  // namespace
}  // namespace maior::tree
