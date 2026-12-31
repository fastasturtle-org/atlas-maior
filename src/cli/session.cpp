#include "cli/session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <future>
#include <utility>

#include "api/access.h"
#include "scan/session_io.h"
#include "server/agent_review.h"
#include "server/map_server.h"
#include "server/state_file.h"
#include "server/system.h"
#include "util/json.h"
#include "util/json_value.h"
#include "util/siphash.h"

namespace maior::cli {
namespace {

constexpr std::string_view kProbe = "maior.session/1";
constexpr std::string_view kFocus = "focus";
constexpr std::string_view kStale = "stale";
constexpr std::string_view kOk = "ok";
constexpr std::size_t kInstanceBytes = 32;
static_assert(kInstanceBytes + 1 + kMaxProposalJsonBytes <= os::kMaxLocalRequest);

std::unexpected<SessionError> problem(int code, std::string error, std::string message) {
  return std::unexpected(SessionError{code, std::move(error), std::move(message)});
}

std::unexpected<SessionError> no_session() {
  return problem(3, "no_session", "No live local session. Use maior open <path>.");
}

std::unexpected<SessionError> unsafe_session() {
  return problem(6, "unverified_session", "Cannot verify the local session owner or root.");
}

bool hex(std::string_view text) {
  return std::ranges::all_of(
      text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool valid_state(std::string_view state) {
  return state == "ready" || state == "scanning" || state == "cancelled" || state == "failed";
}

void update(Session& session, const api::Status& status) {
  switch (status.state) {
    case api::ScanState::scanning:
      session.state = "scanning";
      break;
    case api::ScanState::ready:
      session.state = "ready";
      break;
    case api::ScanState::failed:
      session.state = "failed";
      break;
    case api::ScanState::cancelled:
      session.state = "cancelled";
      break;
  }
  session.scan.reset();
  if (status.ready) session.scan = status.ready->id;
  session.revision.reset();
  if (status.set) session.revision = status.set->revision;
  session.deletion = status.delete_enabled;
}

std::string describe(const Session& session) {
  JsonWriter writer(JsonWriter::Style::compact);
  writer.begin_object();
  writer.key("protocol");
  writer.string(kProbe);
  writer.key("pid");
  writer.signed_integer(session.pid);
  writer.key("started");
  writer.integer(session.started);
  writer.key("instance");
  writer.string(session.instance);
  write_session(writer, session);
  writer.end_object();
  return writer.text();
}

bool desktop_event(std::string_view event, const Session& session, std::string_view url = {}) {
  JsonWriter writer(JsonWriter::Style::compact);
  writer.begin_object();
  writer.key("event");
  writer.string(event);
  if (event != kFocus) {
    writer.key("tree");
    writer.string(session.tree);
    writer.key("root_path");
    writer.string(session.root);
  }
  if (!url.empty()) {
    writer.key("url");
    writer.string(url);
  }
  writer.end_object();
  const auto line = writer.text() + '\n';
  return std::fwrite(line.data(), 1, line.size(), stdout) == line.size() &&
         std::fflush(stdout) == 0;
}

}  // namespace

std::string session_tree(std::string_view root) {
  return std::format("l-{:016x}", siphash24({}, root));
}

std::string session_space() {
  const auto home = server::home_folder();
  if (!home || home->empty() || os::local_start_time() == 0) return {};
  return std::format("{:016x}", siphash24({}, *home));
}

bool valid_session_tree(std::string_view tree) {
  return tree.size() == 18 && tree.starts_with("l-") && hex(tree.substr(2));
}

void write_session(JsonWriter& writer, const Session& session) {
  writer.key("tree");
  writer.string(session.tree);
  writer.key("root_path");
  writer.string(session.root);
  writer.key("mode");
  writer.string(session.mode);
  writer.key("state");
  writer.string(session.state);
  writer.key("scan_id");
  if (session.scan)
    writer.integer(*session.scan);
  else
    writer.null();
  writer.key("revision");
  if (session.revision)
    writer.integer(*session.revision);
  else
    writer.null();
  writer.key("review_enabled");
  writer.boolean(session.review);
  writer.key("delete_enabled");
  writer.boolean(session.deletion);
}

namespace {

SessionResult<Session> probe_session(std::string_view tree, bool listing) {
  if (!valid_session_tree(tree)) return problem(2, "bad_tree", "Expected a local tree id.");
  const auto space = session_space();
  if (space.empty()) return unsafe_session();
  const auto reply = os::ask_local(space, tree, kProbe);
  if (!reply) {
    if (reply.error() == std::errc::no_such_file_or_directory) return no_session();
    return unsafe_session();
  }
  // A live helper retires its own root when it moves. Only discovery may
  // omit that reply. Explicit lookups and all other verification failures
  // still reject the session.
  if (listing && reply->body == kStale) return no_session();
  if (!reply->body) return unsafe_session();
  const auto json = parse_json(*reply->body);
  if (!json) return unsafe_session();
  JsonFields fields(&*json);
  Session session{.tree = fields.text("tree"),
                  .root = fields.text("root_path"),
                  .mode = fields.text("mode"),
                  .state = fields.text("state"),
                  .review = fields.boolean("review_enabled"),
                  .deletion = fields.boolean("delete_enabled"),
                  .pid = reply->pid,
                  .started = reply->started,
                  .instance = fields.text("instance")};
  if (fields.optional("scan_id")) session.scan = fields.count("scan_id");
  if (fields.optional("revision")) session.revision = fields.count("revision");
  if (fields.text("protocol") != kProbe ||
      fields.count("pid") != static_cast<std::uint64_t>(reply->pid) ||
      fields.count("started") != reply->started || !fields.ok() || session.tree != tree ||
      session_tree(session.root) != tree || !valid_state(session.state) ||
      (session.mode != "desktop" && session.mode != "background" && session.mode != "serve") ||
      session.instance.size() != kInstanceBytes || !hex(session.instance))
    return unsafe_session();
  return session;
}

}  // namespace

SessionResult<Session> read_session(std::string_view tree) { return probe_session(tree, false); }

SessionResult<std::vector<Session>> sessions() {
  const auto space = session_space();
  if (space.empty()) return unsafe_session();
  const auto names = os::local_names(space);
  if (!names) return unsafe_session();
  std::vector<Session> found;
  for (const auto& name : *names) {
    if (!valid_session_tree(name)) continue;
    auto session = probe_session(name, true);
    if (session)
      found.push_back(std::move(*session));
    else if (session.error().code != 3)
      return std::unexpected(session.error());
  }
  std::ranges::sort(found, {}, &Session::root);
  return found;
}

SessionResult<std::string> send_session(const Session& session, std::string_view request) {
  const auto space = session_space();
  if (space.empty() || !valid_session_tree(session.tree)) return unsafe_session();
  const auto payload = std::format("{}\n{}", session.instance, request);
  auto reply = os::ask_local(space, session.tree, payload, session.pid, session.started);
  if (!reply && reply.error() != std::errc::no_such_process)
    return problem(1, "request_not_sent", "Could not send the request to the local session.");
  if (!reply || reply->body == kStale)
    return problem(6, "stale_session", "The local session changed. Check its status again.");
  if (!reply->body) return problem(1, "no_reply", "The local session did not reply.");
  return std::move(*reply->body);
}

SessionResult<Session> reuse_session(std::string_view root, bool focus) {
  auto session = read_session(session_tree(root));
  if (!session) return session;
  if (session->root != root) return unsafe_session();
  if (focus) {
    const auto reply = send_session(*session, kFocus);
    if (!reply) return std::unexpected(reply.error());
    if (*reply != kOk) return problem(1, "focus_failed", "The window did not receive the request.");
  }
  return session;
}

void write_reused(const Session& session) { (void)desktop_event("reused", session); }

SessionOwner::SessionOwner(os::LocalPort port, std::string root, std::string mode,
                           os::FileIdentity identity)
    : port_(std::move(port)),
      session_{.tree = session_tree(root),
               .root = std::move(root),
               .mode = std::move(mode),
               .pid = os::process_id(),
               .started = os::local_start_time(),
               .instance = api::make_token().substr(0, kInstanceBytes)},
      identity_(identity) {}

SessionOwner::~SessionOwner() { stop(); }

bool SessionOwner::start(server::MapServer& server, const WorkerLauncher& launch) {
  if (port_.second.get() == -1) return false;
  // Neither listener may dispatch (or emit focus) before both are running
  // and the desktop has received its ready event.
  std::promise<bool> started;
  const auto ready = started.get_future().share();
  const auto listen = [&](const Fd& endpoint) {
    return start_worker(launch, [this, &server, &endpoint, ready](std::stop_token stop) {
      if (!ready.get()) return;
      os::listen_local(endpoint, stop, [&](std::string_view request) {
        try {
          return answer(server, request, stop);
        } catch (...) {
          // A failure formatting the reply can happen after publication.
          return std::string{};
        }
      });
    });
  };
  bool ok = false;
  try {
    listener_ = listen(port_.endpoint);
    second_ = listen(port_.second);
    ok = session_.mode != "desktop" || desktop_event("ready", session_, server.url());
  } catch (...) {
    // The first worker may already be waiting for the second.
  }
  started.set_value(ok);
  if (!ok) stop();
  return ok;
}

void SessionOwner::stop() {
  listener_.request_stop();
  second_.request_stop();
  if (listener_.joinable()) listener_.join();
  if (second_.joinable()) second_.join();
  if (port_.endpoint.get() != -1) os::close_local(port_);
}

std::string SessionOwner::answer(server::MapServer& server, std::string_view request,
                                 std::stop_token stop) {
  if (os::identity_of(session_.root) != identity_) return std::string(kStale);
  if (request == kProbe) {
    server.note_client();
    const auto status = server.service().status();
    auto snapshot = session_;
    update(snapshot, status);
    snapshot.review = status.review_enabled && server.service().agent_review_enabled();
    return describe(snapshot);
  }
  const auto newline = request.find('\n');
  if (newline == request.npos || request.substr(0, newline) != session_.instance)
    return std::string(kStale);
  request.remove_prefix(newline + 1);
  server.note_client();
  if (request == kFocus) {
    if (session_.mode == "desktop") {
      if (!desktop_event(kFocus, session_)) return "failed";
    } else if (!os::desktop_binary().empty()) {
      if (!server.url().starts_with("http://127.0.0.1:") ||
          !server::open_in_browser(server.url(), stop))
        return "failed";
    }
    return std::string(kOk);
  }
  if (request.starts_with('{')) {
    // A second review could wait on the first one's draft and block status
    // and focus again. Refuse it before it reaches the service.
    const std::unique_lock lock(review_, std::try_to_lock);
    if (!lock) return R"({"error":"review_busy","message":"Another review is in progress."})";
    return server::agent_review(server.service(), request);
  }
  return std::string(kStale);
}

}  // namespace maior::cli
