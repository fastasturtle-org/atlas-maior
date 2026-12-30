#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace maior::layout {

int list_candidates();
// `self`: this program, to run the builds in child processes.
int run_bench(const std::filesystem::path& self, const std::vector<std::string_view>& args);
// One build of one candidate from a dump, for a clean peak: prints the numbers on one line.
int build_child(const std::vector<std::string_view>& args);

}  // namespace maior::layout
