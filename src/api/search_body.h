#pragma once

#include <cstdint>
#include <string>

#include "query/search.h"
#include "tree/tree.h"

namespace maior::api {

[[nodiscard]] std::string search_body(std::uint64_t scan_id, const tree::Tree& tree,
                                      const query::SearchResult& result);

}  // namespace maior::api
