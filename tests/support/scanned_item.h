#pragma once

#include <sys/stat.h>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "removal/target.h"

namespace maior::test {

inline removal::TreeItem item_of(const std::filesystem::path& root,
                                 std::vector<std::string> names) {
  std::filesystem::path path = root;
  std::vector<os::FileIdentity> parents;
  for (const std::string& name : names) {
    parents.push_back(os::identity_of(path.generic_string()).value());
    path /= name;
  }
  struct stat st{};
  REQUIRE(::lstat(path.c_str(), &st) == 0);
  const bool dir = S_ISDIR(st.st_mode);
  return removal::TreeItem{.root = root.generic_string(),
                           .names = std::move(names),
                           .dir = dir,
                           .logical = dir ? 0 : static_cast<std::uint64_t>(st.st_size),
                           .modified = to_unix_time(st.st_mtime),
                           .folder = dir ? os::identity_of(path.generic_string()) : std::nullopt,
                           .parents = std::move(parents)};
}

}  // namespace maior::test
