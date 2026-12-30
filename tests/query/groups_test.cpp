#include "query/groups.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

#include "support/sample_tree.h"
#include "tree/builder.h"

namespace maior::query {
namespace {

int group_named(std::string_view name) {
  for (const Group& group : groups()) {
    if (group.name == name) return group.id;
  }
  return -100;
}

TEST_CASE("the group table starts with other and has unique ids") {
  REQUIRE(groups().size() == 12);
  CHECK(groups()[0].id == kOtherGroup);
  CHECK(groups()[0].name == "other");
  CHECK(groups()[1].name == "images");
  for (std::size_t i = 0; i < groups().size(); ++i) CHECK(groups()[i].id == static_cast<int>(i));
}

TEST_CASE("extensions map to groups without regard to case") {
  CHECK(group_of("photo.JPG") == group_named("images"));
  CHECK(group_of("a.tar.gz") == group_named("archives"));
  CHECK(group_of("main.cpp") == group_named("source code"));
  CHECK(group_of("walk.o") == group_named("build output"));
  CHECK(group_of("movie.mkv") == group_named("audio and video"));
  CHECK(group_of("disk.dmg") == group_named("disk images and VM"));
  CHECK(group_of(".gitignore") == kOtherGroup);
  CHECK(group_of("name.") == kOtherGroup);
  CHECK(group_of("name.", "bin") == group_named("applications and binaries"));
  CHECK(group_of("entry." + std::string(20, 'a'), "cache") == group_named("caches and indexes"));
  CHECK(group_of("x.unknownextension") == kOtherGroup);
  CHECK(group_of(std::string(100, 'a') + ".jpg") == group_named("images"));
  CHECK(group_of("lib.DLL") == group_named("applications and binaries"));
  CHECK(group_of("events.ndjson") == group_named("data and databases"));
  CHECK(group_of("pack-1.idx") == group_named("data and databases"));
  CHECK(group_of("app.js.map") == group_named("build output"));
  CHECK(group_of("index.mjs") == group_named("source code"));
}

TEST_CASE("a name without an extension goes by the name or the directory") {
  CHECK(group_of("Makefile") == group_named("source code"));
  CHECK(group_of("multi-pack-index", "pack") == group_named("data and databases"));
  CHECK(group_of("clangd", "bin") == group_named("applications and binaries"));
  CHECK(group_of("Electron", "MacOS") == group_named("applications and binaries"));
  CHECK(group_of("Some Framework", "Some Framework.framework") ==
        group_named("applications and binaries"));
  CHECK(group_of("Other", "Some Framework.framework") == kOtherGroup);
  CHECK(group_of("libfoo-1a2b3c", "deps") == group_named("build output"));
  CHECK(group_of(std::string(38, 'a'), "0f") == group_named("data and databases"));
  CHECK(group_of(std::string(64, 'e'), "c4") == group_named("caches and indexes"));
  CHECK(group_of(std::string(38, 'g'), "0f") == kOtherGroup);
  CHECK(group_of(std::string(10, 'a'), "0f") == kOtherGroup);
  CHECK(group_of(std::string(40, 'a'), "objects") == kOtherGroup);
  CHECK(group_of("index", ".git") == group_named("data and databases"));
  CHECK(group_of("f1a2b3c4d5e6f7a8_0", "Cache_Data") == group_named("caches and indexes"));
  CHECK(group_of("data_1", "GPUCache") == group_named("caches and indexes"));
  CHECK(group_of("3711939609", "tmp") == kOtherGroup);
  CHECK(group_of("notes", "") == kOtherGroup);
  // The directory rules are for names without an extension only.
  CHECK(group_of("x.unknownextension", "bin") == kOtherGroup);
}

TEST_CASE("a hash store is a cache, a loose Git object is data") {
  CHECK(group_of(std::string(38, 'a'), "0f") == group_named("data and databases"));
  CHECK(group_of(std::string(64, 'e'), "c4") == group_named("caches and indexes"));
  CHECK(group_of(std::string(32, 'b'), "c4") == group_named("caches and indexes"));
  CHECK(group_of(std::string(40, 'c'), "c4") == group_named("caches and indexes"));
  CHECK(group_of(std::string(37, 'd'), "c4") == group_named("caches and indexes"));
  CHECK(group_of("index", ".git") == group_named("data and databases"));
  CHECK(group_of("ORIG_HEAD", ".git") == group_named("data and databases"));
  CHECK(group_of("blob_17", "ShaderCache") == group_named("caches and indexes"));
}

TEST_CASE("caches and indexes by extension") {
  for (const char* name : {"x.blob", "x.shard", "x.values", "x.keystream", "x.storagedata", "x.len",
                           "x.storage_i", "x.kotlincristorage", "x.bm25", "x.usearch", "x.DENSE"}) {
    CHECK(group_of(name) == group_named("caches and indexes"));
  }
}

TEST_CASE("packages and dependencies") {
  CHECK(group_of("x.jar") == group_named("packages and dependencies"));
  for (const char* name : {"guava-33.0.jar", "core.aar", "stdlib.klib", "java.base.jmod",
                           "numpy-2.0-cp312-macosx_14_0_arm64.whl", "rake-13.gem",
                           "serde-1.0.crate", "Newtonsoft.Json.13.nupkg", "numpy-2.0.conda",
                           "tool_1.0_arm64.deb", "tool-1.0.rpm", "Installer.pkg"}) {
    CHECK(group_of(name) == group_named("packages and dependencies"));
  }
  for (const char* name : {"app.war", "Main.class", "walk.o", "m.pyc", "libfoo.rlib"}) {
    CHECK(group_of(name) == group_named("build output"));
  }
  for (const char* name : {"app.apk", "app.ipa", "setup.msi", "app.appx"}) {
    CHECK(group_of(name) == group_named("applications and binaries"));
  }
}

TEST_CASE("Git pack files, RocksDB tables and heap dumps are data") {
  for (const char* name :
       {"x.pack", "pack-1.idx", "pack-1.rev", "pack-1.bitmap", "000123.sst", "java_pid42.hprof"}) {
    CHECK(group_of(name) == group_named("data and databases"));
  }
  CHECK(group_of("multi-pack-index", "pack") == group_named("data and databases"));
}

TEST_CASE("disk images, camera raw, and sound and film in one group") {
  for (const char* name : {"Docker.raw", "rootfs.ext4", "Windows.hds", "appliance.ova"}) {
    CHECK(group_of(name) == group_named("disk images and VM"));
  }
  for (const char* name : {"IMG_1.CR3", "DSCF1.raf", "P1.rw2", "IMG_2.cr2"}) {
    CHECK(group_of(name) == group_named("images"));
  }
  CHECK(group_of("x.mp3") == group_of("x.mp4"));
  for (const char* name : {"x.mp3", "x.mp4", "x.flac", "x.mov", "x.wav", "x.mkv"}) {
    CHECK(group_of(name) == group_named("audio and video"));
  }
  CHECK(group_named("audio") == -100);
  CHECK(group_named("video") == -100);
}

TEST_CASE("the color key gives no group to a directory") {
  const tree::Tree tree = test::sample_tree();
  CHECK(file_type_key(tree, tree::kRoot) == kNoGroup);
  const auto a = test::find_child(tree, tree::kRoot, "a");
  CHECK(file_type_key(tree, test::find_child(tree, a, "x")) == kOtherGroup);

  tree::TreeBuilder builder("/r");
  const auto bin = builder.add_dir(tree::kRoot, "bin");
  builder.add_file(bin, "tool", 10, 10);
  const tree::Tree tools = std::move(builder).build();
  const auto tool = test::find_child(tools, test::find_child(tools, tree::kRoot, "bin"), "tool");
  CHECK(file_type_key(tools, tool) == group_named("applications and binaries"));
}

TEST_CASE("the color key reads the folder of a name without an extension") {
  tree::TreeBuilder builder("/r");
  const auto store = builder.add_dir(tree::kRoot, "c4");
  builder.add_file(store, std::string(38, 'a'), 10, 10);
  builder.add_file(store, std::string(64, 'e'), 10, 10);
  builder.add_file(tree::kRoot, "Docker.raw", 10, 10);
  const tree::Tree tree = std::move(builder).build();
  const auto dir = test::find_child(tree, tree::kRoot, "c4");
  CHECK(file_type_key(tree, test::find_child(tree, dir, std::string(38, 'a'))) ==
        group_named("data and databases"));
  CHECK(file_type_key(tree, test::find_child(tree, dir, std::string(64, 'e'))) ==
        group_named("caches and indexes"));
  CHECK(file_type_key(tree, test::find_child(tree, tree::kRoot, "Docker.raw")) ==
        group_named("disk images and VM"));
}

}  // namespace
}  // namespace maior::query
