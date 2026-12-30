#include "cli/args.h"

#include <algorithm>
#include <format>
#include <vector>

#include "util/arg_reader.h"
#include "util/parse_count.h"

namespace maior::cli {
namespace {

constexpr std::string_view kMainUsage =
    "Atlas Maior: disk usage of a directory tree.\n"
    "\n"
    "Usage: maior <COMMAND>\n"
    "\n"
    "Commands:\n"
    "  scan    Scan a directory and print a summary.\n"
    "  serve   Scan a directory and show it as a map in the browser.\n"
    "  open    Open or focus a local folder session.\n"
    "  status  List the current user's local sessions without a new scan.\n"
    "  set     Read a local review list or propose exact paths for review.\n"
    "  ssh     Scan a directory on another host and show the map here, through ssh.\n"
    "  runner  Send a request to the signed runner: probe, scan, bench or serve.\n"
    "  help    Print help for a command: maior help <COMMAND>.\n"
    "\n"
    "Options:\n"
    "  -h, --help     Print help\n"
    "  -V, --version  Print version\n";

constexpr std::string_view kScanUsage =
    "Scan a directory and print a summary.\n"
    "\n"
    "Usage: maior scan [OPTIONS] <PATH>\n"
    "\n"
    "Arguments:\n"
    "  <PATH>  Directory to scan.\n"
    "\n"
    "Options:\n"
    "      --json         Print the summary as JSON.\n"
    "      --reader MODE  walk (default) or mft (Windows asks for admin approval to read\n"
    "                     the local NTFS drive's file table once).\n"
    "      --threads <N>  Number of worker threads (default: number of performance cores,\n"
    "                     at most 8).\n"
    "      --files <N>    File mode: keep a record of each file and list the N largest files.\n"
    "      --diagnostics  Print scan totals and timings as JSON. Omit all paths and names.\n"
    "      --no-mft-timeout\n"
    "                     Lift the scan deadline only with --diagnostics --reader mft.\n"
    "      --cross <DIR>  Scan the file system of the mount point DIR too. Other mount\n"
    "                     points are not scanned. A relative DIR is below <PATH>. Repeat for\n"
    "                     more mount points.\n"
    "  -h, --help         Print help\n";

constexpr std::string_view kServeUsage =
    "Scan a directory and show it as a map in the browser.\n"
    "\n"
    "Usage: maior serve [OPTIONS] <PATH>\n"
    "\n"
    "Serves on 127.0.0.1 until Ctrl-C. The first line of the output is the URL of the page.\n"
    "\n"
    "Arguments:\n"
    "  <PATH>  Directory to scan.\n"
    "\n"
    "Options:\n"
    "      --no-open            Do not open the browser.\n"
    "      --standalone         Do not register this server with the desktop or CLI.\n"
    "      --reader MODE        walk (default) or mft for the first scan. Windows asks for\n"
    "                           admin approval to read the local NTFS drive's file table once.\n"
    "      --desktop            Private pipe helper for a desktop window.\n"
    "      --background         Helper for open. Stops after 15 idle minutes.\n"
    "      --threads <N>        Number of scan threads (default: number of performance cores,\n"
    "                           at most 8).\n"
    "      --port <N>           Port on 127.0.0.1 (default: a free port that the system picks).\n"
    "      --public-url <URL>   Address of a local proxy in front of the server, such as\n"
    "                           http://maior.localhost:1355. Requests to it are accepted too,\n"
    "                           and the printed URL uses it.\n"
    "      --token-file <FILE>  Use the token in FILE. If FILE does not exist, write a new\n"
    "                           token to it, with mode 0600. Default: a new token at each start.\n"
    "      --no-cache           Do not read or save the shape of the last scan.\n"
    "      --from-runner        Set by 'maior runner serve' (not for use by hand): the runner\n"
    "                           keeps its own shape of the last scan.\n"
    "      --allow-delete       Allow the page to delete items forever. Each delete asks in a\n"
    "                           system dialog that only a click on \"Delete forever\" answers.\n"
    "                           Local on macOS and Windows. Remote on macOS and Linux.\n"
    "      --confirm-remote     Set by 'maior ssh --allow-delete' (not for use by hand): each\n"
    "                           delete asks through the standard output, and the maior at the\n"
    "                           other end of ssh shows the dialog. Needs --allow-delete,\n"
    "                           --exit-on-eof and --no-open.\n"
    "      --exit-on-eof        Stop when the standard input ends (for maior ssh).\n"
    "      --ssh-stdio          Internal SSH host transport. Requires --no-open --exit-on-eof.\n"
    "      --cross <DIR>        Scan the file system of the mount point DIR too. Other\n"
    "                           mount points are not scanned. A relative DIR is below <PATH>.\n"
    "                           Repeat for more mount points.\n"
    "  -h, --help               Print help\n";

constexpr std::string_view kSshUsage =
    "Scan a directory on another host and show the map here, through ssh.\n"
    "\n"
    "Usage: maior ssh [OPTIONS] <HOST> [PATH]\n"
    "\n"
    "Runs maior serve on the host through SSH. A matching copy in ~/.local/share/maior/bin\n"
    "takes priority. On a supported Linux host, builds with bundled helpers can install or\n"
    "update ~/.local/share/maior/ssh/maior automatically. No compiler or sudo is needed.\n"
    "The first line is the local URL of the page. Ctrl-C stops the remote server.\n"
    "\n"
    "Arguments:\n"
    "  <HOST>  Host for ssh, as in ~/.ssh/config.\n"
    "  [PATH]  Directory on the host (default: the home folder there).\n"
    "\n"
    "Options:\n"
    "      --no-open            Do not open the browser.\n"
    "      --port <N>           Local port on 127.0.0.1 (default: a free port).\n"
    "      --public-url <URL>   Address of a local proxy in front of the local port, such as\n"
    "                           http://remote.localhost:1355.\n"
    "      --threads <N>        Number of scan threads on the host.\n"
    "      --token-file <FILE>  Token file on the host, as for maior serve.\n"
    "      --cross <DIR>        Mount point on the host to scan too, as for maior serve.\n"
    "                           Repeat for more mount points.\n"
    "      --allow-delete       Allow the page to delete items on the host forever. Each\n"
    "                           delete asks in a system dialog here, which names the host.\n"
    "                           The local computer must run macOS or Windows.\n"
    "  -h, --help               Print help\n";

constexpr std::string_view kVersion = "maior " MAIOR_VERSION "\n";

std::optional<ScanReader> reader_choice(ArgReader& args) {
  const auto mode = args.value();
  if (mode == "walk") return ScanReader::walk;
  if (mode == "mft") return ScanReader::mft;
  return {};
}

std::unexpected<ArgsError> scan_error(std::string message) {
  return std::unexpected(ArgsError{std::move(message), kScanUsage});
}

std::expected<Command, ArgsError> parse_scan(std::span<const std::string_view> args) {
  ScanArgs scan;
  std::optional<std::string> path;
  ArgReader reader(args);
  while (!reader.done()) {
    const std::string_view name = reader.next();
    if (reader.positional() || !name.starts_with('-') || name == "-") {
      if (path) return scan_error(std::format("unexpected argument '{}'", name));
      path = std::string(name);
      continue;
    }
    if (name == "--") continue;
    if (name == "-h" || name == "--help") return Message{kScanUsage};
    if (name == "--json" || name == "--diagnostics" || name == "--no-mft-timeout") {
      if (reader.has_inline_value()) return scan_error(std::format("'{}' takes no value", name));
      bool& flag = name == "--json"          ? scan.json
                   : name == "--diagnostics" ? scan.diagnostics
                                             : scan.no_mft_timeout;
      if (flag) return scan_error(std::format("'{}' cannot be used more than once", name));
      flag = true;
      continue;
    }
    if (name == "--reader") {
      if (scan.reader) return scan_error("'--reader' cannot be used more than once");
      scan.reader = reader_choice(reader);
      if (!scan.reader) return scan_error("'--reader' needs walk or mft");
      continue;
    }
    if (name == "--cross") {
      const bool attached = reader.has_inline_value();
      const auto value = reader.value();
      if (!value || value->empty()) return scan_error("'--cross' needs a directory");
      // A missing directory must never swallow the privacy switch and print a full listing.
      if (!attached && (*value == "--diagnostics" || value->starts_with("--diagnostics=")))
        return scan_error("'--cross' needs a directory");
      scan.cross.emplace_back(*value);
      continue;
    }
    if (name != "--threads" && name != "--files") {
      return scan_error(std::format("unknown option '{}'", name));
    }
    const auto value = reader.value();
    if (!value) return scan_error(std::format("'{}' needs a value", name));
    const auto count = parse_count(*value);
    if (!count) return scan_error(std::format("invalid value '{}' for '{}'", *value, name));

    std::optional<std::size_t>& target = name == "--threads" ? scan.threads : scan.files;
    if (target) return scan_error(std::format("'{}' cannot be used more than once", name));
    target = count;
  }
  if (scan.reader == ScanReader::mft && !scan.cross.empty())
    return scan_error("MFT reads one local volume only");
  if (scan.no_mft_timeout && (!scan.diagnostics || scan.reader != ScanReader::mft))
    return scan_error("'--no-mft-timeout' requires '--diagnostics --reader mft'");
  if (!path) return scan_error("missing <PATH>");
  scan.path = std::move(*path);
  return scan;
}

std::unexpected<ArgsError> serve_error(std::string message) {
  return std::unexpected(ArgsError{std::move(message), kServeUsage});
}

std::expected<Command, ArgsError> parse_serve(std::span<const std::string_view> args) {
  ServeArgs serve;
  std::optional<std::string_view> path;
  std::vector<std::string_view> given;
  ArgReader reader(args);
  while (!reader.done()) {
    const std::string_view arg = reader.next();
    if (reader.positional() || !arg.starts_with('-')) {
      if (path) return serve_error(std::format("unexpected argument '{}'", arg));
      path = arg;
      continue;
    }
    if (arg == "--") continue;
    if (arg == "-h" || arg == "--help") return Message{kServeUsage};
    if (arg == "--cross") {
      const auto value = reader.value();
      if (!value || value->empty()) return serve_error("'--cross' needs a directory");
      serve.cross.emplace_back(*value);
      continue;
    }
    if (std::ranges::contains(given, arg)) {
      return serve_error(std::format("'{}' cannot be used more than once", arg));
    }
    given.push_back(arg);
    if (arg == "--no-open") {
      if (reader.has_inline_value()) return serve_error("'--no-open' takes no value");
      serve.open = false;
    } else if (arg == "--desktop" || arg == "--background" || arg == "--standalone") {
      if (reader.has_inline_value()) return serve_error(std::format("'{}' takes no value", arg));
      if (arg == "--desktop") serve.desktop = true;
      if (arg == "--background") serve.background = true;
      if (arg == "--standalone") serve.standalone = true;
    } else if (arg == "--reader") {
      serve.reader = reader_choice(reader);
      if (!serve.reader) return serve_error("'--reader' needs walk or mft");
    } else if (arg == "--threads") {
      const auto count = reader.count();
      if (!count) return serve_error("'--threads' needs a number");
      serve.threads = count;
    } else if (arg == "--port") {
      serve.port = reader.port();
      if (!serve.port) return serve_error("'--port' needs a number from 1 to 65535");
    } else if (arg == "--public-url") {
      const auto url = reader.value();
      if (!url) return serve_error("'--public-url' needs a value");
      serve.public_origin = parse_web_origin(*url);
      if (!serve.public_origin) {
        return serve_error(
            std::format("invalid URL '{}' for '--public-url'; use http://<host>[:<port>]", *url));
      }
    } else if (arg == "--token-file") {
      const auto file = reader.value();
      if (!file || file->empty()) return serve_error("'--token-file' needs a file");
      serve.token_file = std::string(*file);
    } else if (arg == "--no-cache") {
      if (reader.has_inline_value()) return serve_error("'--no-cache' takes no value");
      serve.no_cache = true;
    } else if (arg == "--from-runner") {
      if (reader.has_inline_value()) return serve_error("'--from-runner' takes no value");
      serve.from_runner = true;
    } else if (arg == "--allow-delete") {
      if (reader.has_inline_value()) return serve_error("'--allow-delete' takes no value");
      serve.allow_delete = true;
    } else if (arg == "--exit-on-eof") {
      if (reader.has_inline_value()) return serve_error("'--exit-on-eof' takes no value");
      serve.exit_on_eof = true;
    } else if (arg == "--ssh-stdio") {
      if (reader.has_inline_value()) return serve_error("'--ssh-stdio' takes no value");
      serve.ssh_stdio = true;
    } else if (arg == "--confirm-remote") {
      if (reader.has_inline_value()) return serve_error("'--confirm-remote' takes no value");
      serve.confirm_remote = true;
    } else {
      return serve_error(std::format("unexpected argument '{}'", arg));
    }
  }
  if (serve.reader && (serve.ssh_stdio || serve.from_runner || serve.confirm_remote ||
                       serve.background || serve.exit_on_eof || !serve.cross.empty()))
    return serve_error("'--reader' is for a local interactive scan only");
  if (serve.ssh_stdio &&
      (!serve.exit_on_eof || serve.open || serve.port || serve.public_origin || serve.token_file ||
       serve.from_runner || serve.desktop || serve.background || serve.standalone ||
       !serve.cross.empty() || serve.allow_delete != serve.confirm_remote)) {
    return serve_error("incompatible SSH stream options");
  }
  if (serve.confirm_remote && (!serve.allow_delete || !serve.exit_on_eof || serve.open)) {
    return serve_error(
        "'--confirm-remote' needs '--allow-delete', '--exit-on-eof' and '--no-open'");
  }
  if (!path) return serve_error("missing <PATH>");
  if ((serve.desktop || serve.background) &&
      ((serve.desktop && serve.background) || serve.standalone || serve.port ||
       serve.public_origin || serve.token_file || serve.exit_on_eof || serve.from_runner ||
       serve.confirm_remote || !serve.cross.empty() || (serve.background && serve.allow_delete)))
    return serve_error("incompatible session helper options");
  if (serve.desktop) serve.open = false;
  serve.path = std::string(*path);
  return serve;
}

std::unexpected<ArgsError> ssh_error(std::string message) {
  return std::unexpected(ArgsError{std::move(message), kSshUsage});
}

std::expected<Command, ArgsError> parse_ssh(std::span<const std::string_view> args) {
  SshArgs ssh;
  std::vector<std::string_view> positionals;
  std::vector<std::string_view> given;
  ArgReader reader(args);
  while (!reader.done()) {
    const std::string_view arg = reader.next();
    if (reader.positional() || !arg.starts_with('-')) {
      positionals.push_back(arg);
      continue;
    }
    if (arg == "--") continue;
    if (arg == "-h" || arg == "--help") return Message{kSshUsage};
    if (arg == "--cross") {
      const auto value = reader.value();
      if (!value || value->empty()) return ssh_error("'--cross' needs a directory");
      ssh.cross.emplace_back(*value);
      continue;
    }
    if (std::ranges::contains(given, arg)) {
      return ssh_error(std::format("'{}' cannot be used more than once", arg));
    }
    given.push_back(arg);
    if (arg == "--no-open") {
      if (reader.has_inline_value()) return ssh_error("'--no-open' takes no value");
      ssh.open = false;
    } else if (arg == "--threads") {
      const auto count = reader.count();
      if (!count) return ssh_error("'--threads' needs a number");
      ssh.threads = count;
    } else if (arg == "--port") {
      ssh.port = reader.port();
      if (!ssh.port) return ssh_error("'--port' needs a number from 1 to 65535");
    } else if (arg == "--public-url") {
      const auto url = reader.value();
      if (!url) return ssh_error("'--public-url' needs a value");
      ssh.public_origin = parse_web_origin(*url);
      if (!ssh.public_origin) {
        return ssh_error(
            std::format("invalid URL '{}' for '--public-url'; use http://<host>[:<port>]", *url));
      }
    } else if (arg == "--token-file") {
      const auto file = reader.value();
      if (!file || file->empty()) return ssh_error("'--token-file' needs a file");
      ssh.token_file = std::string(*file);
    } else if (arg == "--allow-delete") {
      if (reader.has_inline_value()) return ssh_error("'--allow-delete' takes no value");
      ssh.allow_delete = true;
    } else {
      return ssh_error(std::format("unexpected argument '{}'", arg));
    }
  }
  if (positionals.empty()) return ssh_error("missing <HOST>");
  if (positionals.size() > 2)
    return ssh_error(std::format("unexpected argument '{}'", positionals[2]));
  if (positionals[0].empty() || positionals[0].starts_with('-')) {
    return ssh_error(std::format("invalid host '{}'", positionals[0]));
  }
  ssh.host = std::string(positionals[0]);
  if (positionals.size() == 2) {
    if (positionals[1].empty()) return ssh_error("the path is empty");
    ssh.path = std::string(positionals[1]);
  }
  return ssh;
}

std::expected<Command, ArgsError> parse_help(std::span<const std::string_view> args) {
  if (args.empty()) return Message{kMainUsage};
  const std::string_view topic = args.front();
  if (args.size() > 1) {
    return std::unexpected(ArgsError{std::format("unexpected argument '{}'", args[1]), kMainUsage});
  }
  if (topic == "scan") return Message{kScanUsage};
  if (topic == "serve") return Message{kServeUsage};
  if (topic == "ssh") return Message{kSshUsage};
  if (topic == "help") return Message{kMainUsage};
  return std::unexpected(ArgsError{std::format("unknown command '{}'", topic), kMainUsage});
}

}  // namespace

std::expected<Command, ArgsError> parse_command_line(std::span<const std::string_view> args) {
  if (args.empty()) return std::unexpected(ArgsError{"missing command", kMainUsage});
  const std::string_view first = args.front();
  if (first == "scan") return parse_scan(args.subspan(1));
  if (first == "serve") return parse_serve(args.subspan(1));
  if (first == "ssh") return parse_ssh(args.subspan(1));
  if (first == "help") return parse_help(args.subspan(1));
  if (first == "-h" || first == "--help") return Message{kMainUsage};
  if (first == "-V" || first == "--version") return Message{kVersion};
  return std::unexpected(ArgsError{std::format("unknown command '{}'", first), kMainUsage});
}

}  // namespace maior::cli
