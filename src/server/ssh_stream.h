#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "api/message.h"
#include "http/unix_client.h"

namespace maior::server {

struct MapServerOptions;

namespace stream {

using Work = std::function<void()>;
using Launch = std::function<std::jthread(Work)>;

inline constexpr std::string_view kHello = "maior-ssh/1 ";
inline constexpr std::string_view kReady = "maior-ready/1 ";
inline constexpr std::size_t kMaxPending = 32;
inline constexpr std::size_t kMaxRequest = 64 * 1024;
inline constexpr std::size_t kMaxBody = 64 * 1024 * 1024;
inline constexpr std::size_t kMaxReply = kMaxBody + 128;

[[nodiscard]] std::string greeting(std::string_view nonce, bool allow_delete);

// Only the method, tree route and query cross the connection.
[[nodiscard]] std::optional<std::string> call(std::uint64_t id, std::string_view route,
                                              const api::Request& request);

struct Reply {
  std::uint64_t id;
  http::SocketAnswer answer;
};

[[nodiscard]] std::optional<Reply> reply(std::string_view line);

}  // namespace stream

// The host end owns no listener. EOF cancels outstanding questions and the scan.
// send writes a whole line (without '\n') and flushes it.
int serve_ssh_stream(
    MapServerOptions options, std::istream& source, std::function<void(std::string_view)> send,
    stream::Launch launch = [](stream::Work work) { return std::jthread(std::move(work)); });

}  // namespace maior::server
