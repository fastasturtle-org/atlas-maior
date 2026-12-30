#include "scan/statx_mount.h"

#include <catch2/catch_test_macros.hpp>

namespace maior::os {
namespace {

TEST_CASE("a mount root is known only when the attribute mask has its bit") {
  constexpr std::uint64_t kOther = 0x10;
  CHECK(statx_mount_root(kStatxAttrMountRoot, kStatxAttrMountRoot) == true);
  CHECK(statx_mount_root(kStatxAttrMountRoot | kOther, kOther) == false);
  CHECK_FALSE(statx_mount_root(kOther, kOther).has_value());
  CHECK_FALSE(statx_mount_root(0, kStatxAttrMountRoot).has_value());
}

}  // namespace
}  // namespace maior::os
