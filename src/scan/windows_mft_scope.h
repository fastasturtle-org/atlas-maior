#pragma once

#include "mft/catalog.h"

namespace maior::os::win {

// Must run as the requesting user. Only a child of a verified open directory
// can enter the answer. No volume handle is available to this code.
[[nodiscard]] bool send_scope(const mft::Request& request, std::string_view root,
                              const mft::Catalog& catalog, mft::Emit emit,
                              FunctionRef<bool()> cancelled, mft::ReaderReport* report = nullptr);

}  // namespace maior::os::win
