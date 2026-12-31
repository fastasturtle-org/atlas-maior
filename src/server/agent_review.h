#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace maior::server {

class Service;

// Both the command line and the owner of the selected session enforce this batch size.
inline constexpr std::size_t kMaxProposalPaths = 1000;

// Only the owner-checked local session dispatches here, after selecting its own live tree.
[[nodiscard]] std::string agent_review(Service& service, std::string_view request);

}  // namespace maior::server
