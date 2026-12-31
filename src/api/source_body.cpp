#include "api/source_body.h"

#include "util/json.h"
#include "util/json_value.h"

namespace maior::api {
namespace {

constexpr auto kCompact = JsonWriter::Style::compact;

void optional_text(JsonWriter& w, const std::optional<std::string>& text) {
  if (text) {
    w.string(*text);
  } else {
    w.null();
  }
}

void write_remote(JsonWriter& w, const RemoteInfo& remote) {
  w.begin_object();
  w.string("host", remote.host);
  w.string("path", remote.path);
  w.string("state", remote.state);
  w.key("problem");
  optional_text(w, remote.problem);
  w.key("message");
  optional_text(w, remote.message);
  w.string("local_version", remote.local_version);
  w.key("command");
  optional_text(w, remote.command);
  w.end_object();
}

}  // namespace

std::string sources_body(std::string_view local_root, std::span<const SourceInfo> hosts) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.begin_array("sources");
  w.begin_object();
  w.string("id", "local");
  w.string("kind", "local");
  w.string("root_path", local_root);
  w.end_object();
  for (const SourceInfo& host : hosts) {
    w.begin_object();
    w.string("id", host.id);
    w.string("kind", "ssh");
    w.string("host", host.remote.host);
    w.string("root_path", host.remote.path);
    w.string("state", host.remote.state);
    w.key("problem");
    optional_text(w, host.remote.problem);
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

std::string opened_body(const Opened& opened) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.string("id", opened.id);
  w.boolean("created", opened.created);
  w.end_object();
  return w.text();
}

std::string hosts_body(std::span<const std::string> names) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.begin_array("hosts");
  for (const std::string& name : names) {
    w.begin_object();
    w.string("name", name);
    w.string("from", "config");
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

std::string remote_status_body(const RemoteInfo& remote, std::string_view build) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.string("build", build);
  w.key("remote");
  write_remote(w, remote);
  w.end_object();
  return w.text();
}

std::optional<std::string> host_status_body(std::string_view remote_body, const RemoteInfo& remote,
                                            std::string_view build) {
  const auto parsed = parse_json(remote_body);
  if (!parsed || parsed->object() == nullptr) return std::nullopt;
  JsonWriter w(kCompact);
  w.begin_object();
  bool has_build = false;
  for (const JsonMember& member : *parsed->object()) {
    if (member.key == "remote") continue;
    w.key(member.key);
    if (member.key == "build") {
      w.string(build);
      has_build = true;
    } else {
      write_json(w, member.value);
    }
  }
  if (!has_build) {
    w.string("build", build);
  }
  w.key("remote");
  write_remote(w, remote);
  w.end_object();
  return w.text();
}

}  // namespace maior::api
