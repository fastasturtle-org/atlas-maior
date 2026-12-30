#pragma once

#include <filesystem>
#include <set>

#include "runner/paths.h"
#include "runner/serve.h"
#include "support/temp_dir.h"

namespace maior::runner::test {

// State dir, a home whose protected dir is readable, a small tree, and a fake maior that just
// prints the counts the benchmark reads.
struct RunnerEnv {
  RunnerEnv();

  maior::test::TempDir state;
  maior::test::TempDir home;
  maior::test::TempDir tree;
  Context context;
};

// What the client checks for: an empty bundle executable and plist.
void fake_install(const Paths& paths);

[[nodiscard]] std::set<std::filesystem::path> files_below(const std::filesystem::path& dir);

}  // namespace maior::runner::test
