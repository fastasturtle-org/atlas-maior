#pragma once

#include <cstdint>
#include <string>

#include "util/file_identity.h"

namespace maior::os {

struct DriveReview {
  FileIdentity identity;
  std::uint64_t creation_ticks = 0;
  std::string account_sid;
  std::string owner_sid;

  bool operator==(const DriveReview&) const = default;
};

}  // namespace maior::os
