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
  w.key("host");
  w.string(remote.host);
  w.key("path");
  w.string(remote.path);
  w.key("state");
  w.string(remote.state);
  w.key("problem");
  optional_text(w, remote.problem);
  w.key("message");
  optional_text(w, remote.message);
  w.key("local_version");
  w.string(remote.local_version);
  w.key("command");
  optional_text(w, remote.command);
  w.end_object();
}

}  // namespace

std::string sources_body(std::string_view local_root, std::span<const SourceInfo> hosts) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("sources");
  w.begin_array();
  w.begin_object();
  w.key("id");
  w.string("local");
  w.key("kind");
  w.string("local");
  w.key("root_path");
  w.string(local_root);
  w.end_object();
  for (const SourceInfo& host : hosts) {
    w.begin_object();
    w.key("id");
    w.string(host.id);
    w.key("kind");
    w.string("ssh");
    w.key("host");
    w.string(host.remote.host);
    w.key("root_path");
    w.string(host.remote.path);
    w.key("state");
    w.string(host.remote.state);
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
  w.key("id");
  w.string(opened.id);
  w.key("created");
  w.boolean(opened.created);
  w.end_object();
  return w.text();
}

std::string hosts_body(std::span<const std::string> names) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("hosts");
  w.begin_array();
  for (const std::string& name : names) {
    w.begin_object();
    w.key("name");
    w.string(name);
    w.key("from");
    w.string("config");
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

std::string remote_status_body(const RemoteInfo& remote, std::string_view build) {
  JsonWriter w(kCompact);
  w.begin_object();
  w.key("build");
  w.string(build);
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
    w.key("build");
    w.string(build);
  }
  w.key("remote");
  write_remote(w, remote);
  w.end_object();
  return w.text();
}

}  // namespace maior::api
