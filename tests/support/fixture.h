#pragma once

#include <cstdint>
#include <filesystem>
#include <utility>
#include <vector>

#include "support/temp_dir.h"

namespace maior::test {

// A tree with nested directories, empty files, a sparse file and files of known sizes.
class Fixture {
 public:
  static constexpr std::uint64_t kSparseSize = 64 * 1024 * 1024;

  Fixture();

  [[nodiscard]] const std::filesystem::path& root() const { return dir_.path(); }

  std::uint64_t files = 0;
  std::uint64_t dirs = 7;  // a, a/aa, a/aa/aaa, b, b/bb, b/bb/bbb, c
  std::uint64_t logical = 0;
  std::vector<std::filesystem::path> file_paths;

 private:
  TempDir dir_;
};

// (KiB, path) for each directory, from /usr/bin/du -k.
[[nodiscard]] std::vector<std::pair<std::uint64_t, std::filesystem::path>> du_k(
    const std::filesystem::path& root);

}  // namespace maior::test
