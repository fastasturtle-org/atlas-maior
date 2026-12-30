#include "api/json_body.h"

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
  w.key("error");
  w.string(code);
  w.key("message");
  w.string(message);
  w.end_object();
  return json_response(status, w.text());
}

Response stale_scan(std::uint64_t current) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("error");
  w.string("stale_scan");
  w.key("message");
  w.string("the last scan is gone; reload");
  w.key("scan_id");
  w.integer(current);
  w.end_object();
  return json_response(409, w.text());
}

Response revision_body(std::uint64_t revision) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("revision");
  w.integer(revision);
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

void write_node_id(JsonWriter& w, std::string_view key, NodeRef node) {
  w.key(key);
  if (node == tree::kNoNode) {
    w.null();
  } else {
    w.integer(node.value());
  }
}

void write_optional_string(JsonWriter& w, std::string_view key, bool present,
                           std::string_view value) {
  w.key(key);
  if (present) {
    w.string(value);
  } else {
    w.null();
  }
}

}  // namespace maior::api
