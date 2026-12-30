#include "server/guided_pass.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <format>

#include "store/protected_paths.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "tree/builder.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

constexpr SipKey kSalt{1, 2};

// root/a/b/f1 (400), root/a/f2 (100), root/c/f3 (300), root/d (200): a shape and the files.
struct Sample {
  test::TempDir temp;
  std::string root;
  store::Shape shape;

  Sample() {
    root = fs::canonical(temp.path()).generic_string();
    test::write_file(temp.path() / "a/b/f1", 400);
    test::write_file(temp.path() / "a/f2", 100);
    test::write_file(temp.path() / "c/f3", 300);
    test::write_file(temp.path() / "d", 200);
    tree::TreeBuilder b(root);
    const auto a = b.add_dir(tree::kRoot, "a");
    const auto ab = b.add_dir(a, "b");
    b.add_file(ab, "f1", 400, 400);
    b.add_file(a, "f2", 100, 100);
    const auto c = b.add_dir(tree::kRoot, "c");
    b.add_file(c, "f3", 300, 300);
    b.add_file(tree::kRoot, "d", 200, 200);
    shape = store::make_shape(std::move(b).build(), 1, kSalt, 1, {});
  }
};

std::vector<std::string> found(const GuidedNames& pass) {
  std::vector<std::string> out;
  for (const auto& name : pass.names) {
    if (!name.empty()) out.push_back(name);
  }
  std::ranges::sort(out);
  return out;
}

TEST_CASE("the guided pass gives the names of the shape back") {
  const Sample sample;
  REQUIRE(sample.shape.blocks.size() == 8);
  const auto pass = guided_names(sample.root, sample.shape);
  CHECK(found(pass) == std::vector<std::string>{"a", "b", "c", "d", "f1", "f2", "f3"});
  CHECK(pass.names[0].empty());
  CHECK(pass.folders == 4);  // the root, a, a/b and c
  CHECK(pass.entries == 7);
}

TEST_CASE("the guided pass stops at its limits and at gone folders") {
  Sample sample;
  CHECK(found(guided_names(sample.root, sample.shape, {.folders = 1})) ==
        std::vector<std::string>{"a", "c", "d"});
  CHECK(found(guided_names(sample.root, sample.shape, {.entries = 2})).size() == 2);
  CHECK(found(guided_names(sample.root, sample.shape, {.time = std::chrono::milliseconds(0)}))
            .empty());
  for (int i = 0; i < 3000; ++i) test::write_file(sample.temp.path() / std::format("many{}", i), 1);
  const auto few = guided_names(sample.root, sample.shape, {.per_folder = 100});
  CHECK(few.entries <= 100 + 4);  // the root, then a, a/b and c
  fs::remove_all(sample.temp.path() / "a");
  CHECK(found(guided_names(sample.root, sample.shape)) == std::vector<std::string>{"c", "d", "f3"});
  CHECK(found(guided_names(sample.root + "/gone", sample.shape)).empty());
}

TEST_CASE("the guided pass does not follow a link out of the root", "[posix]") {
  Sample sample;
  const test::TempDir outside;
  test::write_file(outside.path() / "b/f1", 400);
  fs::remove_all(sample.temp.path() / "a");
  fs::create_directory_symlink(outside.path(), sample.temp.path() / "a");
  CHECK(found(guided_names(sample.root, sample.shape)) ==
        std::vector<std::string>{"a", "c", "d", "f3"});
}

TEST_CASE("the guided pass names nothing below a protected folder") {
  Sample plain;
  const std::vector<std::string> folders{store::path_key(plain.root + "/a")};
  tree::TreeBuilder b(plain.root);
  const auto a = b.add_dir(tree::kRoot, "a");
  const auto ab = b.add_dir(a, "b");
  b.add_file(ab, "f1", 400, 400);
  b.add_file(a, "f2", 100, 100);
  const auto c = b.add_dir(tree::kRoot, "c");
  b.add_file(c, "f3", 300, 300);
  const auto shape = store::make_shape(std::move(b).build(), 1, kSalt, 1, folders);
  CHECK(found(guided_names(plain.root, shape)) == std::vector<std::string>{"a", "c", "f3"});
}

TEST_CASE("a stop ends the guided pass at once") {
  Sample sample;
  for (int i = 0; i < 3000; ++i) test::write_file(sample.temp.path() / std::format("many{}", i), 1);
  std::stop_source stop;
  stop.request_stop();
  const auto start = std::chrono::steady_clock::now();
  const auto pass = guided_names(sample.root, sample.shape, {}, stop.get_token());
  CHECK(pass.folders == 0);
  CHECK(found(pass).empty());
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(50));
}

TEST_CASE("the guided pass enters no folder on another device", "[posix]") {
  CHECK_FALSE(same_device(1, std::nullopt));
  CHECK(same_device(1, 1));
  CHECK_FALSE(same_device(1, 2));
  // "/dev" is a file system of its own on macOS (devfs) and Linux (devtmpfs).
  const auto root = os::Dir::open("/");
  const auto dev = os::Dir::open("/dev");
  REQUIRE(root);
  REQUIRE(dev);
  CHECK_FALSE(same_device(root->info()->dev, dev->info()->dev));
  const test::TempDir temp;
  std::filesystem::create_directory(temp.path() / "sub");
  const auto top = os::Dir::open(temp.path());
  REQUIRE(top);
  const auto sub = top->open_at("sub");
  REQUIRE(sub);
  CHECK(same_device(top->info()->dev, sub->info()->dev));
}

}  // namespace
}  // namespace maior::server
