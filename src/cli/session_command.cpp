#include "cli/session_command.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <print>
#include <thread>
#include <vector>

#include "cli/review_command.h"
#include "cli/session.h"
#include "removal/dialog.h"
#include "server/agent_review.h"
#include "ssh/checks.h"
#include "util/arg_reader.h"
#include "util/json.h"
#include "util/utf8.h"

namespace maior::cli {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr std::string_view kHelp =
    "Usage: maior open <PATH> [--wait] [--timeout SECONDS] [--no-open] [--json]\n"
    "       maior status [--tree ID|PATH] [--json]\n"
    "       maior set list [--tree ID|PATH] [--json]\n"
    "       maior set add [--tree ID|PATH] [--json] -- PATH...\n\n"
    "Open reuses the exact local root. With no window installed it uses the browser,\n"
    "or a headless server without a display. --no-open skips windows and the browser.\n"
    "A background server stops after 15 idle minutes. A desktop server stops with\n"
    "its window. --wait waits for the scan (default timeout 300 s).\n"
    "Status lists the current user's local sessions. It starts no scan.\n"
    "Set adds paths as one review. Use --tree when several roots match.\n"
    "If set add exits 7, check set list before proposing again.\n"
    "Only a person can confirm removal in the app.\n";

struct Options {
  std::string_view command;
  bool json = false;
  bool wait = false;
  bool headless = false;
  std::chrono::seconds timeout{300};
  std::optional<std::string> tree;
  std::vector<std::string> paths;
};

std::unexpected<SessionError> error(int code, std::string name, std::string message) {
  return std::unexpected(SessionError{code, std::move(name), std::move(message)});
}

std::unexpected<SessionError> usage(std::string message) {
  return error(2, "usage", std::move(message));
}

SessionResult<Options> parse(std::span<const std::string_view> args) {
  Options options{.command = args.front()};
  if (options.command == "set") {
    options.command = "set.list";
    if (args.size() > 1 && !args[1].starts_with('-')) {
      if (args[1] == "add")
        options.command = "set.add";
      else if (args[1] != "list")
        return usage("Use maior set list or maior set add.");
      args = args.subspan(1);
    }
  }
  ArgReader reader(args.subspan(1));
  std::vector<std::string_view> seen;
  while (!reader.done()) {
    const auto name = reader.next();
    if (reader.positional() || !name.starts_with('-')) {
      options.paths.emplace_back(name);
      continue;
    }
    if (name == "--") continue;
    if (std::ranges::contains(seen, name)) return usage("Repeated option.");
    seen.push_back(name);
    if (name == "--timeout" && options.command == "open") {
      const auto seconds = reader.count();
      if (!seconds || *seconds == 0 || *seconds > 86400)
        return usage("Expected --timeout 1..86400.");
      options.timeout = std::chrono::seconds(*seconds);
    } else if (name == "--tree" && options.command != "open") {
      const auto tree = reader.value();
      if (!tree || tree->empty()) return usage("Expected a tree id or root after --tree.");
      options.tree = std::string(*tree);
    } else if (reader.has_inline_value()) {
      return usage("Unexpected option value.");
    } else if (name == "--json") {
      options.json = true;
    } else if (name == "--wait" && options.command == "open") {
      options.wait = true;
    } else if (name == "--no-open" && options.command == "open") {
      options.headless = true;
    } else {
      return usage("Unknown session option. See maior help open.");
    }
  }
  if (options.command == "open" && options.paths.size() != 1)
    return usage("Open takes one local folder.");
  if (options.command == "status" && !options.paths.empty()) return usage("Status takes no paths.");
  if (options.command == "set.list" && !options.paths.empty())
    return usage("Set list takes no paths.");
  if (options.command == "set.add" &&
      (options.paths.empty() || options.paths.size() > server::kMaxProposalPaths))
    return usage(std::format("Set add takes between 1 and {} paths.", server::kMaxProposalPaths));
  return options;
}

SessionResult<std::string> directory(const std::string& path) {
  if (path.empty() || invalid_utf8_offset(path) != path.size())
    return usage("Expected a non-empty UTF-8 path.");
  const fs::path input(path);
  if ((input.has_root_name() &&
       (input.root_name().native().size() != 2 || !input.has_root_directory())) ||
      (input.has_root_directory() && !input.is_absolute()))
    return usage("Use a full local drive path such as C:/work or a relative path.");
  std::error_code issue;
  const auto canonical = fs::canonical(input, issue);
  if (issue || !fs::is_directory(canonical, issue))
    return error(4, "not_found", "Cannot open this folder.");
  const auto text = canonical.generic_string();
  if (invalid_utf8_offset(text) != text.size()) return usage("The folder path is not UTF-8.");
  return text;
}

SessionResult<Session> selected(std::string_view tree) {
  if (valid_session_tree(tree)) return read_session(tree);
  if (ssh::valid_tree_id(tree)) return usage("Expected a local tree id or folder.");
  const auto root = directory(std::string(tree));
  if (!root && (tree.starts_with("l-") || tree.starts_with("h-") || tree.starts_with("s-")))
    return usage("Expected a live local tree id or an existing folder.");
  if (!root) return std::unexpected(root.error());
  return reuse_session(*root, false);
}

SessionResult<int> launch(const std::string& root, bool headless) {
  const auto binary = os::executable_path();
  if (!binary) return error(1, "launch_failed", "Cannot locate the installed CLI.");
  std::error_code issue;
  const auto cli = fs::canonical(*binary, issue);
  if (issue) return error(1, "launch_failed", "Cannot resolve the installed CLI.");
  const auto name = os::desktop_binary();
  const auto window = cli.parent_path() / name;
  std::vector<std::string> argv;
  if (!headless && !name.empty() && fs::is_regular_file(fs::symlink_status(window, issue))) {
    const auto actual = fs::canonical(window, issue);
    if (issue || actual.parent_path() != cli.parent_path())
      return error(1, "launch_failed", "The desktop program is outside the installation.");
    argv = {actual.string(), "--", root};
  } else {
    argv = {cli.string(), "serve", "--background"};
    if (headless || name.empty()) argv.emplace_back("--no-open");
    argv.emplace_back("--");
    argv.push_back(root);
  }
  const auto child = os::spawn(argv, os::Output::discard, os::Output::discard, os::Input::detached);
  if (!child) return error(1, "launch_failed", "Could not start the local session.");
  return child->pid;
}

SessionResult<Session> open_folder(const Options& options) {
  const auto root = directory(options.paths.front());
  if (!root) return std::unexpected(root.error());
  const auto identity = os::identity_of(*root);
  if (!identity) return error(4, "not_found", "Cannot verify the folder.");
  const auto deadline = Clock::now() + options.timeout;
  auto session = reuse_session(*root, !options.headless);
  if (!session && session.error().code == 3) {
    auto child = launch(*root, options.headless);
    if (!child) return std::unexpected(child.error());
    const auto startup = std::min(deadline, Clock::now() + 15s);
    do {
      std::this_thread::sleep_for(40ms);
      session = reuse_session(*root, false);
      if (session || session.error().code != 3) break;
    } while (Clock::now() < startup);
    if (!session && session.error().code == 3)
      return error(1, "launch_failed", "The local session did not start.");
  }
  if (!session) return session;
  const auto instance = session->instance;
  while (options.wait && session->state == "scanning") {
    if (Clock::now() >= deadline) return error(5, "not_ready", "The scan is still running.");
    std::this_thread::sleep_for(100ms);
    session = reuse_session(*root, false);
    if (!session || session->instance != instance)
      return error(6, "stale_session", "The session changed while waiting for the scan.");
  }
  if (os::identity_of(*root) != identity)
    return error(6, "changed", "The folder changed while opening.");
  if (session->state == "failed") return error(1, "scan_failed", "The scan failed.");
  if (session->state == "cancelled") return error(5, "cancelled", "The scan was cancelled.");
  return session;
}

void schema(JsonWriter& writer, std::string_view command) {
  writer.key("schema");
  writer.string(std::format("maior.{}/1", command));
}

int report(std::string_view command, bool json, const SessionError& problem) {
  if (json) {
    JsonWriter writer(JsonWriter::Style::compact);
    writer.begin_object();
    schema(writer, command);
    writer.key("error");
    writer.string(problem.error);
    writer.key("message");
    writer.string(problem.message);
    if (problem.tree) {
      writer.key("tree");
      writer.string(*problem.tree);
    }
    if (problem.path) {
      writer.key("path");
      writer.string(*problem.path);
    }
    if (problem.scan) {
      writer.key("scan_id");
      writer.integer(*problem.scan);
    }
    writer.end_object();
    std::print("{}\n", writer.text());
  } else {
    const auto path = problem.path ? removal::shown_path(*problem.path) + " — " : std::string();
    std::print(stderr, "maior: {}{}\n", path, removal::shown_path(problem.message));
  }
  return problem.code;
}

int show(const Options& options, const std::vector<Session>& found) {
  const bool list = options.command == "status";
  if (options.json) {
    JsonWriter writer(JsonWriter::Style::compact);
    writer.begin_object();
    schema(writer, options.command);
    if (list) {
      writer.key("sessions");
      writer.begin_array();
    }
    for (const auto& session : found) {
      if (list) writer.begin_object();
      write_session(writer, session);
      if (list) writer.end_object();
    }
    if (list) writer.end_array();
    writer.end_object();
    std::print("{}\n", writer.text());
  } else {
    if (found.empty()) std::print(stderr, "No live local session. Use maior open <path>.\n");
    for (const auto& session : found)
      std::print("{}  {}  {}\n", session.tree, session.state, removal::shown_path(session.root));
  }
  return found.empty() ? 3 : 0;
}

}  // namespace

int run_session_command(std::span<const std::string_view> args) {
  const auto flags =
      args.first(static_cast<std::size_t>(std::ranges::find(args, "--") - args.begin()));
  const bool json = std::ranges::contains(flags, "--json");
  if (std::ranges::contains(flags, "--help") || std::ranges::contains(flags, "-h") ||
      args.front() == "help") {
    std::print("{}", kHelp);
    return 0;
  }
  const auto options = parse(args);
  if (!options) {
    const auto command = args.front() == "set"
                             ? (args.size() > 1 && args[1] == "add" ? "set.add" : "set.list")
                             : args.front();
    return report(command, json, options.error());
  }
  if (options->command.starts_with("set.")) {
    std::optional<Session> target;
    if (options->tree) {
      auto session = selected(*options->tree);
      if (!session) return report(options->command, json, session.error());
      target = std::move(*session);
    }
    const auto answer = review_command(target, options->paths, json);
    if (!answer) return report(options->command, json, answer.error());
    std::print("{}\n", *answer);
    return 0;
  }
  if (options->command == "open" || options->tree) {
    const auto session =
        options->command == "open" ? open_folder(*options) : selected(*options->tree);
    if (!session) return report(options->command, json, session.error());
    return show(*options, {*session});
  }
  const auto found = sessions();
  if (!found) return report(options->command, json, found.error());
  return show(*options, *found);
}

}  // namespace maior::cli
