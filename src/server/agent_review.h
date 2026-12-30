#pragma once

#include <string>
#include <string_view>

namespace maior::server {

class Service;

// Only the owner-checked local session dispatches here, after selecting its own live tree.
[[nodiscard]] std::string agent_review(Service& service, std::string_view request);

}  // namespace maior::server
