#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "api/message.h"
#include "query/treemap.h"
#include "tree/tree.h"
#include "util/json.h"
#include "util/unix_time.h"

namespace maior::api {

inline constexpr auto kCompact = JsonWriter::Style::compact;

[[nodiscard]] Response json_response(int status, std::string body);
[[nodiscard]] Response error(int status, std::string_view code, std::string_view message);
// 409 with the current scan id, so the page can reload.
[[nodiscard]] Response stale_scan(std::uint64_t current);
[[nodiscard]] Response revision_body(std::uint64_t revision);

void write_time(JsonWriter& w, std::string_view key, std::optional<UnixTime> time);
// -1 for kNoNode.
void write_wire_id(JsonWriter& w, tree::NodeRef node);
// null for kNoNode.
void write_node_id(JsonWriter& w, std::string_view key, tree::NodeRef node);
void write_optional_string(JsonWriter& w, std::string_view key,
                           std::optional<std::string_view> value);
void write_optional_string(JsonWriter& w, std::string_view key, bool present,
                           std::string_view value);
void write_box(JsonWriter& w, const treemap::Rect& box);
void write_map_rect(JsonWriter& w, const query::MapRect& rect, int age);

}  // namespace maior::api
