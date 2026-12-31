#include "api/json_body.h"

#include <cmath>

namespace maior::api {

using tree::NodeRef;

Response json_response(int status, std::string body) {
  return Response{
      .status = status,
      .content_type = "application/json; charset=utf-8",
      .body = std::move(body),
      .headers = {{"Cache-Control", "no-store"}, {"X-Content-Type-Options", "nosniff"}},
  };
}

Response error(int status, std::string_view code, std::string_view message) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.string("error", code);
  w.string("message", message);
  w.end_object();
  return json_response(status, w.text());
}

Response stale_scan(std::uint64_t current) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.string("error", "stale_scan");
  w.string("message", "the last scan is gone; reload");
  w.integer("scan_id", current);
  w.end_object();
  return json_response(409, w.text());
}

Response revision_body(std::uint64_t revision) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.integer("revision", revision);
  w.end_object();
  return json_response(200, w.text());
}

void write_time(JsonWriter& w, std::string_view key, std::optional<UnixTime> time) {
  w.key(key);
  if (time) {
    w.integer(*time);
  } else {
    w.null();
  }
}

void write_wire_id(JsonWriter& w, NodeRef node) {
  if (node == tree::kNoNode) {
    w.signed_integer(-1);
  } else {
    w.integer(node.value());
  }
}

// Round the edges so adjacent rectangles share the same boundary.
void write_box(JsonWriter& w, const treemap::Rect& box) {
  const auto tenths = [](double value) { return std::round(value * 10.0) / 10.0; };
  const double x = tenths(box.x);
  const double y = tenths(box.y);
  w.tenths(x);
  w.tenths(y);
  w.tenths(tenths(box.x + box.w) - x);
  w.tenths(tenths(box.y + box.h) - y);
}

void write_map_rect(JsonWriter& w, const query::MapRect& rect, int age) {
  w.begin_array();
  write_wire_id(w, rect.node);
  write_wire_id(w, rect.parent);
  w.integer(rect.depth);
  w.integer(static_cast<std::uint64_t>(rect.kind));
  w.signed_integer(rect.color);
  write_box(w, rect.box);
  w.signed_integer(age);
  w.end_array();
}

void write_node_id(JsonWriter& w, std::string_view key, NodeRef node) {
  w.key(key);
  if (node == tree::kNoNode) {
    w.null();
  } else {
    w.integer(node.value());
  }
}

void write_optional_string(JsonWriter& w, std::string_view key,
                           std::optional<std::string_view> value) {
  w.key(key);
  if (value) {
    w.string(*value);
  } else {
    w.null();
  }
}

void write_optional_string(JsonWriter& w, std::string_view key, bool present,
                           std::string_view value) {
  write_optional_string(w, key, present ? std::optional{value} : std::nullopt);
}

}  // namespace maior::api
