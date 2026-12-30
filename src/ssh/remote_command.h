#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace maior::ssh {

// Prefer the user's installation. Only the second location belongs to automatic delivery.
inline constexpr std::string_view kRemoteBinary = ".local/share/maior/bin/maior";
inline constexpr std::string_view kManagedBinary = ".local/share/maior/ssh/maior";

// Exit codes of the remote command before the server starts.
inline constexpr int kRemoteMissing = 127;
inline constexpr int kRemoteBroken = 126;
inline constexpr int kRemoteOtherVersion = 125;

// A word for a POSIX shell: in single quotes, so nothing in it expands. A leading "~/" stays
// outside the quotes, so the shell on the host puts its home folder there.
[[nodiscard]] std::string shell_word(std::string_view text);

// What the server on the host gets.
struct RemoteServe {
  std::uint16_t port = 0;
  std::optional<std::string> public_url;  // none: the server prints http://127.0.0.1:<port>
  std::optional<std::size_t> threads;
  std::optional<std::string> token_file;
  std::vector<std::string> cross;
  bool stdio = false;         // a private stream without a port, public URL or token file
  bool allow_delete = false;  // adds --allow-delete --confirm-remote
  std::optional<std::string> path;
};

// The command line that ssh runs on the host: checks the binary and its version, then starts
// `maior serve --exit-on-eof` on 127.0.0.1:<port> or the private SSH stream.
[[nodiscard]] std::string remote_command(const RemoteServe& serve, std::string_view version);

// The text that `maior --version` prints, without the line end.
[[nodiscard]] std::string_view version_text();

// Output of a host for a terminal or a log: no escape sequence or other control character (a tab
// stays), no bad UTF-8.
[[nodiscard]] std::string terminal_text(std::string_view line);

// The token of the line `<origin>/#token=<token>` that a server prints first; nullopt for another
// line.
[[nodiscard]] std::optional<std::string_view> server_url_token(std::string_view line,
                                                               std::string_view origin);

}  // namespace maior::ssh
