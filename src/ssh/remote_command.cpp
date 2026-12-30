#include "ssh/remote_command.h"

#include <algorithm>
#include <format>

#include "api/access.h"
#include "util/utf8.h"

namespace maior::ssh {
namespace {

// A quote or a backslash goes outside the quotes, escaped: fish takes \\ and \' inside single
// quotes as escapes, POSIX shells and csh do not.
std::string single_quoted(std::string_view text) {
  std::string word = "'";
  for (const char c : text) {
    if (c == '\'' || c == '\\') {
      word += "'\\";
      word += c;
      word += "'";
    } else {
      word += c;
    }
  }
  return word + "'";
}

bool token_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '_';
}

}  // namespace

std::string_view version_text() { return "maior " MAIOR_VERSION; }

std::string shell_word(std::string_view text) {
  if (text == "~") return "~";
  if (text.starts_with("~/")) {
    const std::string_view rest = text.substr(2);
    return rest.empty() ? "~/" : "~/" + single_quoted(rest);
  }
  return single_quoted(text);
}

std::string remote_command(const RemoteServe& serve, std::string_view version) {
  // A manually installed compatible binary wins, even after a different release installed
  // its managed copy. A version probe must not read the subsequent SSH protocol from stdin.
  const std::string script = std::format(
      "result={}; for b in \"$HOME/{}\" \"$HOME/{}\"; do "
      "if [ \"$b\" = \"$HOME/{}\" ]; then "
      "for part in .local .local/share .local/share/maior .local/share/maior/ssh {}; do "
      "[ ! -L \"$HOME/$part\" ] || continue 2; done; fi; "
      "[ -f \"$b\" ] && [ -x \"$b\" ] || continue; "
      "result={}; v=$(\"$b\" --version </dev/null 2>/dev/null) || continue; "
      "result={}; [ \"$v\" = \"$1\" ] || continue; "
      "shift; exec \"$b\" serve \"$@\"; done; exit \"$result\"",
      kRemoteMissing, kRemoteBinary, kManagedBinary, kManagedBinary, kManagedBinary, kRemoteBroken,
      kRemoteOtherVersion);
  std::string command = std::format("sh -c {} maior-ssh {} --no-open --exit-on-eof",
                                    single_quoted(script), single_quoted(version));
  if (serve.stdio) {
    command += " --ssh-stdio";
  } else {
    command += std::format(" --port {}", serve.port);
    if (serve.public_url) command += " --public-url " + single_quoted(*serve.public_url);
    if (serve.threads) command += std::format(" --threads {}", *serve.threads);
    if (serve.token_file) command += " --token-file " + shell_word(*serve.token_file);
    for (const std::string& cross : serve.cross) command += " --cross " + shell_word(cross);
  }
  if (serve.allow_delete) command += " --allow-delete --confirm-remote";
  command += " -- " + shell_word(serve.path.value_or("~"));
  return command;
}

std::string terminal_text(std::string_view line) {
  // A repeated, malformed or old startup URL must never become a diagnostic.
  if (line.contains("/#token=") || line.contains("/?token=")) return "[session URL omitted]";
  const std::string text = to_utf8_lossy(line);
  std::string safe;
  for (std::size_t i = 0; i < text.size();) {
    char32_t code = 0;
    const std::size_t size = decode_utf8(text, i, code);
    if (code != U'\t' && control_char(code)) {
      safe += "\uFFFD";
    } else {
      safe.append(text, i, size);
    }
    i += size;
  }
  return safe;
}

// Only the URL with a token is taken: a login script or a banner on the host may print other
// URLs.
std::optional<std::string_view> server_url_token(std::string_view line, std::string_view origin) {
  if (line.ends_with('\r')) line.remove_suffix(1);
  const std::string prefix = std::format("{}/#token=", origin);
  if (!line.starts_with(prefix)) return std::nullopt;
  const std::string_view token = line.substr(prefix.size());
  if (token.size() < api::kMinTokenSize || token.size() > api::kMaxTokenSize ||
      !std::ranges::all_of(token, token_char)) {
    return std::nullopt;
  }
  return token;
}

}  // namespace maior::ssh
