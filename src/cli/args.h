#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "scan/scan.h"
#include "util/web_origin.h"

namespace maior::cli {

struct ScanArgs {
  std::string path;
  bool json = false;
  bool diagnostics = false;
  bool no_mft_timeout = false;
  std::optional<std::size_t> threads;
  std::optional<std::size_t> files;
  std::vector<std::string> cross;
  std::optional<ScanReader> reader;
};

struct ServeArgs {
  std::string path;
  bool open = true;
  std::optional<std::size_t> threads;
  std::optional<std::uint16_t> port;
  std::optional<WebOrigin> public_origin;
  std::optional<std::string> token_file;
  bool no_cache = false;
  bool from_runner = false;
  bool allow_delete = false;
  bool confirm_remote = false;  // ask through the standard streams (maior ssh --allow-delete)
  bool exit_on_eof = false;
  bool ssh_stdio = false;  // private host transport for the desktop
  bool desktop = false;
  bool background = false;
  bool standalone = false;
  std::vector<std::string> cross;
  std::optional<ScanReader> reader;
};

struct SshArgs {
  std::string host;
  std::optional<std::string> path;  // on the host; none: the home folder there
  bool open = true;
  std::optional<std::size_t> threads;
  std::optional<std::uint16_t> port;  // the local end
  std::optional<WebOrigin> public_origin;
  std::optional<std::string> token_file;  // on the host
  std::vector<std::string> cross;         // on the host
  bool allow_delete = false;              // on the host; the dialog is here
};

struct Message {
  std::string_view text;
};

using Command = std::variant<ScanArgs, ServeArgs, SshArgs, Message>;

struct ArgsError {
  std::string message;
  std::string_view usage;
};

[[nodiscard]] std::expected<Command, ArgsError> parse_command_line(
    std::span<const std::string_view> args);

}  // namespace maior::cli
