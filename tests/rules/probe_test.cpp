#include <sys/stat.h>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "rules/probe_read.h"
#include "rules/rule_trees.h"
#include "support/temp_dir.h"

namespace maior::rules {
namespace {

namespace fs = std::filesystem;
using test::at;

void write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

// The tree has `p/place/` with a file `f` in every case: what is on disk differs.
struct Disk {
  test::TempDir dir;
  fs::path root = dir.path() / "root";
  tree::Tree tree = test::rule_tree(root.string(), {"p/place/f"});
  ProbeIo io = disk_probe_io(tree, root.string());

  std::expected<std::string, std::error_code> read(std::string_view file = "f") {
    return io.read_head(at(tree, "p/place"), file);
  }
};

TEST_CASE("the probe reads the head of a regular file in the place", "[rules][probe][posix]") {
  Disk disk;
  write(disk.root / "p/place/f", "/home/me/work/wt1\n");
  CHECK(disk.read() == "/home/me/work/wt1\n");
  write(disk.root / "p/place/f", std::string(10000, 'x'));
  const auto head = disk.read();
  REQUIRE(head);
  CHECK(head->size() == kProbeHead);
}

TEST_CASE("the probe never follows a link", "[rules][probe][posix]") {
  Disk disk;
  write(disk.dir.path() / "secret/f", "secret");
  fs::create_directories(disk.root / "p/place");
  SECTION("the file is a link") {
    fs::create_symlink(disk.dir.path() / "secret/f", disk.root / "p/place/f");
    CHECK_FALSE(disk.read());
  }
  SECTION("the place is a link") {
    fs::remove(disk.root / "p/place");
    fs::create_directory_symlink(disk.dir.path() / "secret", disk.root / "p/place");
    CHECK_FALSE(disk.read());
  }
  SECTION("a folder on the way was swapped for a link after the scan") {
    fs::remove_all(disk.root / "p");
    fs::create_directories(disk.dir.path() / "elsewhere/place");
    write(disk.dir.path() / "elsewhere/place/f", "secret");
    fs::create_directory_symlink(disk.dir.path() / "elsewhere", disk.root / "p");
    CHECK_FALSE(disk.read());
  }
}

TEST_CASE("the probe reads only regular files", "[rules][probe][posix]") {
  Disk disk;
  fs::create_directories(disk.root / "p/place");
#if !defined(_WIN32)
  SECTION("a FIFO with no writer") {
    REQUIRE(::mkfifo((disk.root / "p/place/f").c_str(), 0600) == 0);
    CHECK_FALSE(disk.read());
  }
#endif
  SECTION("a folder") {
    fs::create_directory(disk.root / "p/place/f");
    CHECK_FALSE(disk.read());
  }
  SECTION("missing") { CHECK_FALSE(disk.read()); }
}

TEST_CASE("the existence check walks from the home folder and stops at a link",
          "[rules][probe][posix]") {
  Disk disk;
  fs::create_directories(disk.root / "work/main");
  fs::create_directories(disk.dir.path() / "nas/x");
  fs::create_directory_symlink(disk.dir.path() / "gone", disk.root / "dangling");
  fs::create_directory_symlink(disk.dir.path() / "nas", disk.root / "nas");
  const std::string home = disk.root.string();
  CHECK(disk.io.exists(home + "/work/main") == true);
  CHECK(disk.io.exists(home + "/work/old") == false);
  CHECK(disk.io.exists(home + "/none/deeper") == false);
  // The last part may be a link: it is there.
  CHECK(disk.io.exists(home + "/dangling") == true);
  // A link on the way (a network share, a cloud folder): not followed, so not known.
  CHECK_FALSE(disk.io.exists(home + "/nas/x").has_value());
  CHECK_FALSE(disk.io.exists(home + "/nas/none").has_value());
}

TEST_CASE("the probe does not read in a folder that the scan did not enter",
          "[rules][probe][posix]") {
  Disk disk;
  write(disk.root / "p/place/f", "/x\n");
  const std::vector<tree::NodeRef> not_entered{at(disk.tree, "p")};
  const ProbeIo io = disk_probe_io(disk.tree, disk.root.string(), not_entered);
  CHECK_FALSE(io.read_head(at(disk.tree, "p/place"), "f"));
  CHECK(disk.read() == "/x\n");
}

}  // namespace
}  // namespace maior::rules
