#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "scan/os.h"
#include "util/worker.h"

namespace maior {
class JsonWriter;
namespace server {
class MapServer;
}
namespace cli {

// The CLI keeps its decimal limit on the JSON alone. The local channel carries the
// instance id, a newline and the JSON together in a frame of at most 1 MiB.
inline constexpr std::size_t kMaxProposalJsonBytes = 1'000'000;

struct Session {
  std::string tree;
  std::string root;
  std::string mode;
  std::string state;
  std::optional<std::uint64_t> scan;
  std::optional<std::uint64_t> revision;
  bool review = false;
  bool deletion = false;
  // These bind requests to one process. Do not copy them into command output.
  int pid = 0;
  std::uint64_t started = 0;
  std::string instance;
};

struct SessionError {
  int code;
  std::string error;
  std::string message;
  std::optional<std::string> path = std::nullopt;
  std::optional<std::uint64_t> scan = std::nullopt;
  std::optional<std::string> tree = std::nullopt;
};

template <class T>
using SessionResult = std::expected<T, SessionError>;

[[nodiscard]] std::string session_tree(std::string_view root);
[[nodiscard]] std::string session_space();
[[nodiscard]] bool valid_session_tree(std::string_view tree);
[[nodiscard]] SessionResult<Session> read_session(std::string_view tree);
[[nodiscard]] SessionResult<std::vector<Session>> sessions();
[[nodiscard]] SessionResult<std::string> send_session(const Session& session,
                                                      std::string_view request);
[[nodiscard]] SessionResult<Session> reuse_session(std::string_view root, bool focus);

void write_session(JsonWriter& writer, const Session& session);
void write_reused(const Session& session);

class SessionOwner {
 public:
  SessionOwner(os::LocalPort port, std::string root, std::string mode, os::FileIdentity identity);
  SessionOwner(const SessionOwner&) = delete;
  SessionOwner& operator=(const SessionOwner&) = delete;
  ~SessionOwner();

  [[nodiscard]] bool start(server::MapServer& server, const WorkerLauncher& launch = {});
  void stop();

 private:
  std::string answer(server::MapServer& server, std::string_view request, std::stop_token stop);

  os::LocalPort port_;
  const Session session_;
  os::FileIdentity identity_;
  std::mutex review_;
  std::jthread listener_;
  std::jthread second_;
};

}  // namespace cli
}  // namespace maior
