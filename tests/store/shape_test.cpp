#include "store/shape.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <random>

#include "store/protected_paths.h"
#include "store/shape_map.h"
#include "support/sample_tree.h"
#include "support/synthetic_tree.h"
#include "support/temp_dir.h"
#include "tree/builder.h"

namespace maior::store {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kKey = 0x1234;
constexpr SipKey kSalt{0x0706050403020100ULL, 0x0f0e0d0c0b0a0908ULL};

std::span<const std::byte> bytes_of(const std::string& text) {
  return std::as_bytes(std::span(text.data(), text.size()));
}

std::optional<Shape> read(const std::string& bytes, std::uint64_t key = kKey) {
  return decode(bytes_of(bytes), key);
}

// The checksum of the format, so a test can change a byte and keep the file valid.
void seal(std::string& bytes) {
  std::uint64_t value = 0xcbf29ce484222325ULL;
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    const unsigned byte = (i >= 72 && i < 80) ? 0u : static_cast<unsigned char>(bytes[i]);
    value = (value ^ byte) * 0x100000001b3ULL;
  }
  for (int i = 0; i < 8; ++i) bytes[72 + i] = static_cast<char>((value >> (8 * i)) & 0xff);
}

void put32(std::string& bytes, std::size_t at, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) bytes[at + i] = static_cast<char>((value >> (8 * i)) & 0xff);
}

Shape small_shape() {
  Shape shape{.key = kKey,
              .salt = kSalt,
              .files = 3,
              .dirs = 1,
              .allocated = 10,
              .finished_unix_ms = 1797000000000};
  shape.blocks = {{.hash = 0, .size = 10, .parent = kNoParent, .dir = true},
                  {.hash = 11, .size = 6, .parent = 0, .dir = true},
                  {.hash = 12, .size = 3, .parent = 0, .dir = false},
                  {.hash = 13, .size = 4, .parent = 1, .dir = false}};
  return shape;
}

std::size_t block_at(std::size_t index) { return kShapeHeaderBytes + kShapeBlockBytes * index; }

TEST_CASE("siphash gives the published values") {
  CHECK(siphash24(kSalt, "") == 0x726fdb47dd0e0e31ULL);
  std::string fifteen;
  for (char c = 0; c < 15; ++c) fifteen.push_back(c);
  CHECK(siphash24(kSalt, fifteen) == 0xa129ca6149be45e5ULL);
}

TEST_CASE("a shape fits 43,687 blocks in one MB") {
  CHECK(kShapeMaxBlocks == 43'687);
  CHECK(kShapeHeaderBytes + kShapeBlockBytes * kShapeMaxBlocks <= kShapeMaxBytes);
}

TEST_CASE("a shape of a tree reads back the same") {
  const tree::Tree tree = test::sample_tree();
  const Shape shape = make_shape(tree, kKey, kSalt, 1797000000000, {});
  CHECK(shape.blocks.size() == tree.size() - 1);  // the empty folder has no size
  CHECK(shape.files == tree.files(tree::kRoot));
  CHECK(shape.allocated == tree.allocated(tree::kRoot));
  CHECK(shape.blocks[0].hash == 0);
  CHECK(shape.blocks[1].hash == path_hash(kSalt, "b"));
  const auto back = read(encode(shape));
  REQUIRE(back);
  CHECK(*back == shape);
}

TEST_CASE("the reader refuses a file that breaks the frame") {
  const std::string good = encode(small_shape());
  REQUIRE(read(good));
  CHECK_FALSE(read(good, kKey + 1));
  CHECK_FALSE(read(good.substr(0, 79)));
  CHECK_FALSE(read(good.substr(0, good.size() - 1)));
  std::string magic = good;
  magic[0] = 'X';
  seal(magic);
  CHECK_FALSE(read(magic));
  std::string version = good;
  version[8] = 2;
  seal(version);
  CHECK_FALSE(read(version));
  std::string count = good;
  put32(count, 12, 5);
  seal(count);
  CHECK_FALSE(read(count));
  std::string none = good.substr(0, kShapeHeaderBytes);
  put32(none, 12, 0);
  seal(none);
  CHECK_FALSE(read(none));
  std::string damaged = good;
  damaged[block_at(2) + 8] ^= 1;
  CHECK_FALSE(read(damaged));
  std::string big(kShapeMaxBytes + 1, '\0');
  std::ranges::copy(good, big.begin());
  CHECK_FALSE(read(big));
}

TEST_CASE("the reader refuses each broken rule even with a valid checksum") {
  const auto refused = [](auto change) {
    Shape shape = small_shape();
    change(shape);
    return !read(encode(shape));
  };
  CHECK(refused([](Shape& s) { s.blocks[3].parent = 3; }));
  CHECK(refused([](Shape& s) { s.blocks[1].parent = 3; }));
  CHECK(refused([](Shape& s) { s.blocks[3].parent = 2; }));  // a file as parent
  CHECK(refused([](Shape& s) { s.blocks[0].parent = 0; }));
  CHECK(refused([](Shape& s) { s.blocks[0].dir = false; }));
  CHECK(refused([](Shape& s) { s.blocks[0].size = 11; }));
  CHECK(refused([](Shape& s) { s.blocks[2].size = 5; }));  // 6 + 5 > 10
  CHECK(refused([](Shape& s) { s.blocks[3].size = 7; }));  // 7 > 6
  CHECK(refused([](Shape& s) { s.blocks[3].parent = kNoParent; }));
  CHECK(refused([](Shape& s) {
    s.blocks[1].size = UINT64_MAX;
    s.blocks[2].size = 2;
  }));
  std::string kind = encode(small_shape());
  kind[block_at(2) + 20] = 2;
  seal(kind);
  CHECK_FALSE(read(kind));
  std::string pad = encode(small_shape());
  pad[block_at(1) + 23] = 1;
  seal(pad);
  CHECK_FALSE(read(pad));
}

TEST_CASE("the reader takes any bytes without a crash") {
  std::mt19937_64 random(7);
  const std::string good = encode(small_shape());
  for (int round = 0; round < 20'000; ++round) {
    std::string bytes = good;
    const int changes = 1 + static_cast<int>(random() % 4);
    for (int i = 0; i < changes; ++i) bytes[random() % bytes.size()] = static_cast<char>(random());
    if (random() % 3 == 0) bytes.resize(random() % (bytes.size() + 48));
    if (random() % 2 == 0 && bytes.size() >= kShapeHeaderBytes) seal(bytes);
    (void)read(bytes);
  }
  for (int round = 0; round < 2'000; ++round) {
    Shape shape = small_shape();
    shape.blocks.resize(1 + random() % 40);
    for (auto& block : shape.blocks) {
      block = {.hash = random(),
               .size = random() % 3 == 0 ? random() : random() % 100,
               .parent = static_cast<std::uint32_t>(random() % 3 == 0 ? random() : random() % 40),
               .dir = random() % 2 == 0};
    }
    (void)read(encode(shape));
  }
}

TEST_CASE("the writer keeps the largest blocks of a large tree within one MB") {
  const tree::Tree tree = test::synthetic_tree({.seed = 3, .nodes = 3'000'000});
  const Shape shape = make_shape(tree, kKey, kSalt, 1, {});
  REQUIRE(shape.blocks.size() == kShapeMaxBlocks);
  CHECK(encode(shape).size() <= kShapeMaxBytes);
  for (std::size_t i = 1; i < shape.blocks.size(); ++i) REQUIRE(shape.blocks[i].parent < i);
  const auto smallest = std::ranges::min(shape.blocks, {}, &ShapeBlock::size).size;
  const auto kept_larger = std::ranges::count_if(
      shape.blocks, [&](const ShapeBlock& block) { return block.size > smallest; });
  std::size_t larger = 0;
  for (std::uint32_t i = 0; i < tree.size(); ++i)
    larger += tree.allocated(tree::NodeRef(i)) > smallest;
  CHECK(static_cast<std::size_t>(kept_larger) == larger);
  CHECK(read(encode(shape)));
}

tree::Tree home_tree(std::string_view root) {
  tree::TreeBuilder b(root);
  const auto library = b.add_dir(tree::kRoot, "Library");
  const auto mail = b.add_dir(library, "Mail");
  const auto v10 = b.add_dir(mail, "V10");
  b.add_file(v10, "mbox", 500, 500);
  const auto caches = b.add_dir(library, "Caches");
  b.add_file(caches, "big", 300, 300);
  const auto documents = b.add_dir(tree::kRoot, "Documents");
  b.add_file(documents, "secret.txt", 200, 200);
  return std::move(b).build();
}

const ShapeBlock& block_of(const Shape& shape, std::string_view path) {
  const auto hash = path_hash(shape.salt, path);
  const auto found = std::ranges::find(shape.blocks, hash, &ShapeBlock::hash);
  REQUIRE(found != shape.blocks.end());
  return *found;
}

TEST_CASE("blocks inside a protected folder have no hash") {
  const std::vector<std::string> homes{"/h"};
  const auto folders = protected_folders(homes);
  const Shape shape = make_shape(home_tree("/h"), kKey, kSalt, 1, folders);
  CHECK(block_of(shape, "Library/Mail").dir);
  CHECK(block_of(shape, "Library/Caches/big").size == 300);
  CHECK(block_of(shape, "Documents").size == 200);
  const auto zero = std::ranges::count(shape.blocks, std::uint64_t{0}, &ShapeBlock::hash);
  CHECK(zero == 4);  // the root, V10, mbox and secret.txt
  for (const auto* path : {"Library/Mail/V10", "Library/Mail/V10/mbox", "Documents/secret.txt"}) {
    CHECK(std::ranges::count(shape.blocks, path_hash(kSalt, path), &ShapeBlock::hash) == 0);
  }
  const Shape data = make_shape(home_tree("/System/Volumes/Data/h"), kKey, kSalt, 1, folders);
  CHECK(std::ranges::count(data.blocks, std::uint64_t{0}, &ShapeBlock::hash) == 4);
  const Shape inside = make_shape(home_tree("/h/Documents/work"), kKey, kSalt, 1, folders);
  CHECK(std::ranges::count(inside.blocks, std::uint64_t{0}, &ShapeBlock::hash) ==
        std::ssize(inside.blocks));
}

TEST_CASE("the protected list follows the letter case rules of the system") {
  const std::vector<std::string> homes{"/Users/Me"};
  const auto folders = protected_folders(homes);
  const Shape other_case = make_shape(home_tree("/users/me"), kKey, kSalt, 1, folders);
#if defined(__APPLE__) || defined(_WIN32)
  CHECK(std::ranges::count(other_case.blocks, std::uint64_t{0}, &ShapeBlock::hash) == 4);
  CHECK(path_key("/Users/Me/Library") == path_key("/users/me/library"));
#else
  CHECK(std::ranges::count(other_case.blocks, std::uint64_t{0}, &ShapeBlock::hash) == 1);
  CHECK(path_key("/Users/Me/Library") != path_key("/users/me/library"));
#endif
}

TEST_CASE("a drive or filesystem preview follows whole protected path components") {
  tree::TreeBuilder b("/");
  const auto users = b.add_dir(tree::kRoot, "Users");
  const auto account = b.add_dir(users, "Me");
  const auto docs = b.add_dir(account, "Documents");
  const auto nested = b.add_dir(docs, "Private");
  b.add_file(nested, "secret.txt", 400, 400);
  const auto neighbor = b.add_dir(account, "Documents-old");
  b.add_file(neighbor, "visible.txt", 200, 200);
  const auto folders = protected_folders(std::vector<std::string>{"/Users/Me"});
  const auto shape = make_shape(std::move(b).build(), kKey, kSalt, 1, folders);
  CHECK(block_of(shape, "Users/Me/Documents-old/visible.txt").size == 200);
  CHECK(block_of(shape, "Users/Me/Documents").dir);
  CHECK(std::ranges::count(shape.blocks, std::uint64_t{0}, &ShapeBlock::hash) == 3);
}

#if defined(_WIN32)
TEST_CASE("a Windows drive preview keeps protected files unnamed") {
  CHECK(path_key("C:/Users/Ігор/Документы") == path_key("c:/users/ІГОР/документы"));
  tree::TreeBuilder b("C:/");
  const auto users = b.add_dir(tree::kRoot, "Users");
  const auto user = b.add_dir(users, "Me");
  const auto documents = b.add_dir(user, "Documents");
  b.add_file(documents, "secret.txt", 100, 100);
  b.add_file(user, "visible.txt", 200, 200);
  const auto folders = protected_folders(std::vector<std::string>{"c:/users/me"});
  const auto shape = make_shape(std::move(b).build(), kKey, kSalt, 1, folders);
  CHECK(block_of(shape, "Users/Me/visible.txt").size == 200);
  CHECK(block_of(shape, "Users/Me/Documents").dir);
  CHECK(std::ranges::count(shape.blocks, std::uint64_t{0}, &ShapeBlock::hash) == 2);
}
#endif

TEST_CASE("each save has its own salt") {
  const SipKey one = new_salt();
  const SipKey two = new_salt();
  CHECK(one != two);
  CHECK(path_hash(one, "Library/Caches") != path_hash(two, "Library/Caches"));
}

TEST_CASE("the layout puts a folder before its children in its own box") {
  const Shape shape = small_shape();
  const auto rects = lay_out(shape, 100, 50);
  REQUIRE(rects.size() == 4);
  CHECK(rects[0].block == 0);
  CHECK(rects[0].box == treemap::Rect{0, 0, 100, 50});
  double area = 0;
  for (const ShapeRect& rect : rects) {
    if (rect.parent == 0) area += rect.box.area();
    if (rect.block == 3) {
      CHECK(rect.parent == 1);
      CHECK(rect.depth == 2);
    }
  }
  CHECK(area == 5000.0 * 9 / 10);
  CHECK(lay_out(shape, 100, 50, 45).size() == 2);
}

TEST_CASE("a saved shape opens only as a private file", "[posix]") {
  const test::TempDir temp;
  const fs::path dir = temp.path() / "last-scan";
  fs::create_directory(dir);
  fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace);
  const fs::path file = dir / "key.shape";
  const Shape shape = small_shape();
  REQUIRE(save(file, shape));
  CHECK(fs::status(file).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
  CHECK(load(file, kKey) == shape);
  CHECK_FALSE(load(file, kKey + 1));
  fs::permissions(file, fs::perms::group_read | fs::perms::others_read, fs::perm_options::add);
  CHECK_FALSE(load(file, kKey));
  fs::remove(file);
  {
    std::ofstream out(file, std::ios::binary);
    out << encode(shape) << std::string(kShapeMaxBytes, '\0');
  }
  fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
  CHECK_FALSE(load(file, kKey));
}

}  // namespace
}  // namespace maior::store
