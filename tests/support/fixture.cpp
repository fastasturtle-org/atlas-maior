#include "support/fixture.h"

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "support/files.h"

namespace maior::test {
namespace {

struct FileSpec {
  std::string_view path;
  std::uint64_t size;
};

constexpr FileSpec kFiles[] = {
    {"top.bin", 50'000},       {"empty-top", 0},
    {"a/a1.bin", 10'000},      {"a/empty-a", 0},
    {"a/aa/aa1.bin", 200'000}, {"a/aa/aa2.bin", 4'096},
    {"b/b1.bin", 3},           {"b/bb/bbb/deep.bin", 70'000},
};

constexpr std::string_view kEmptyDirs[] = {"a/aa/aaa", "c"};

}  // namespace

Fixture::Fixture() {
  for (const auto& [path, size] : kFiles) {
    write_file(root() / path, size);
    logical += size;
    file_paths.push_back(root() / path);
  }
  for (const std::string_view dir : kEmptyDirs) std::filesystem::create_directories(root() / dir);

  const auto sparse = root() / "b/sparse.bin";
  write_sparse_file(sparse, kSparseSize);
  if (allocated_bytes(sparse) >= kSparseSize / 2) {
    throw std::runtime_error("the file system did not make a sparse file");
  }
  logical += kSparseSize;
  file_paths.push_back(sparse);
  files = file_paths.size();
}

std::vector<std::pair<std::uint64_t, std::filesystem::path>> du_k(
    const std::filesystem::path& root) {
  const CommandResult du = run_command("/usr/bin/du -k " + quoted(root));
  if (du.exit_code != 0) throw std::runtime_error("du failed: " + du.err);
  std::vector<std::pair<std::uint64_t, std::filesystem::path>> lines;
  std::istringstream in(du.out);
  std::string line;
  while (std::getline(in, line)) {
    const auto tab = line.find('\t');
    lines.emplace_back(std::stoull(line.substr(0, tab)), line.substr(tab + 1));
  }
  return lines;
}

}  // namespace maior::test
