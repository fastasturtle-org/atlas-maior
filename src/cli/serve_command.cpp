#include "cli/serve_command.h"

#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <print>
#include <thread>

#include "cli/session.h"
#include "cli/summary.h"
#include "removal/channel.h"
#include "removal/dialog.h"
#include "removal/serial_confirmation.h"
#include "rules/builtin.h"
#include "scan/os.h"
#include "server/delete_log.h"
#include "server/map_server.h"
#include "server/set_file.h"
#include "server/ssh_stream.h"
#include "server/state_file.h"
#include "server/system.h"
#include "server/token_file.h"
#include "server/web_assets.h"
#include "ssh/bundle.h"
#include "ssh/install.h"
#include "util/utf8.h"

namespace maior::cli {
namespace {

// The question lines of --confirm-remote go out whole: one write of the line and its end, then a
// flush. The URL line goes before them.
void write_stdout_line(std::string_view line) {
  std::string text(line);
  text += '\n';
  std::fwrite(text.data(), 1, text.size(), stdout);
  std::fflush(stdout);
}

void wait_for_idle(server::MapServer& server, std::stop_token stop) {
  using namespace std::chrono_literals;
  std::mutex mutex;
  std::condition_variable_any wake;
  std::unique_lock lock(mutex);
  while (!stop.stop_requested()) {
    wake.wait_for(lock, stop, 10s, [] { return false; });
    if (stop.stop_requested() || !server.idle_for(15min)) continue;
    if (server.service().status().state == api::ScanState::scanning ||
        !server.sources().list().empty()) {
      server.note_client();
      continue;
    }
    (void)os::terminate(os::process_id());
    return;
  }
}

}  // namespace

int run_serve(const ServeArgs& args) {
  if (args.ssh_stdio && (!os::kFeatures.confirm_channel || !os::ssh_stream_handles())) {
    std::print(stderr, "maior: unsupported SSH stream endpoint\n");
    return 2;
  }
  if (args.confirm_remote && !os::kFeatures.confirm_channel) {
    std::print(stderr, "maior: --confirm-remote is not supported on {}\n", os::system_name());
    return 2;
  }
  const bool remote_dialog = args.confirm_remote && os::kFeatures.confirm_channel;
  if (args.allow_delete && !os::kFeatures.confirm_dialog && !remote_dialog) {
    std::print(stderr,
               "maior: --allow-delete is not possible on {}: delete needs a local confirmation "
               "dialog, and there is none yet\n",
               os::system_name());
    return 2;
  }
  std::error_code error;
  const auto root = std::filesystem::canonical(args.path, error);
  if (!error && !std::filesystem::is_directory(root, error) && !error) {
    error = std::make_error_code(std::errc::not_a_directory);
  }
  if (error) {
    std::print(stderr, "maior: cannot serve {}: {}\n", to_utf8_lossy(args.path),
               error_message(error));
    return 1;
  }
  if (args.desktop && (!os::desktop_pipes() || !std::filesystem::path(args.path).is_absolute())) {
    std::print(stderr,
               "maior: --desktop needs private input and output pipes and an absolute folder\n");
    return 2;
  }
  std::unique_ptr<SessionOwner> pending;
  if (!args.standalone && !args.from_runner && !args.exit_on_eof && !args.confirm_remote) {
    const auto path = root.generic_string();
    const auto space = session_space();
    const auto identity = os::identity_of(path);
    if (space.empty() || !identity || invalid_utf8_offset(path) != path.size()) {
      if (args.desktop || args.background) {
        std::print(stderr, "maior: local session access is unavailable for this account or root\n");
        return 1;
      }
    } else {
      auto port = os::bind_local(space, session_tree(path), true);
      if (!port) {
        if (port.error() == std::errc::address_in_use) {
          // On Unix a competing owner can have its lock just before bind().
          auto prior = reuse_session(path, args.open || args.desktop);
          const auto start_limit = std::chrono::steady_clock::now() + std::chrono::seconds(2);
          while (!prior && prior.error().code == 3 &&
                 std::chrono::steady_clock::now() < start_limit) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            prior = reuse_session(path, args.open || args.desktop);
          }
          if (!prior) {
            std::print(stderr, "maior: {}\n", prior.error().message);
            return prior.error().code;
          }
          if (args.desktop)
            write_reused(*prior);
          else if (!args.background)
            std::print("Already open in {}.\n", prior->tree);
          return 0;
        }
        std::print(stderr, "maior: cannot register the local session: {}\n",
                   error_message(port.error()));
        return 1;
      }
      pending = std::make_unique<SessionOwner>(std::move(*port), path,
                                               args.desktop      ? "desktop"
                                               : args.background ? "background"
                                                                 : "serve",
                                               *identity);
    }
  }
  std::optional<std::string> token;
  if (args.token_file) {
    auto loaded = server::load_or_create_token(*args.token_file);
    if (!loaded) {
      std::print(stderr, "maior: {}\n", loaded.error());
      return 1;
    }
    token = std::move(*loaded);
  }
  std::shared_ptr<removal::ChannelConfirmation> channel;
  std::optional<server::DeleteOptions> deletion;
  if (args.desktop) os::set_alert_owner_for_desktop();
  // One dialog at a time for the local tree and every host.
  std::shared_ptr<removal::Confirmation> confirmation;
  if (args.allow_delete) {
    if (!remote_dialog) {
      confirmation = std::make_shared<removal::SerialConfirmation>(removal::system_dialog());
    } else if (!args.ssh_stdio) {
      os::ignore_broken_pipe();
      channel = std::make_shared<removal::ChannelConfirmation>(write_stdout_line);
      confirmation = channel;
    }
    deletion = server::DeleteOptions{.confirmation = confirmation,
                                     .home = server::home_folder().value_or(""),
                                     .memory = os::page_memory(),
                                     .set_file = server::default_delete_set_file(),
                                     .log_file = server::default_delete_log_file(),
                                     .remote_confirmation = remote_dialog};
  }
  auto paths = server::default_rule_paths();
  auto cache = server::last_scan_options(root.generic_string(), args.cross, args.no_cache,
                                         args.from_runner, paths);
  if (cache) cache->log = [](const std::string& line) { std::print(stderr, "maior: {}\n", line); };
  const bool local_ssh = os::kFeatures.ssh_sources && !args.exit_on_eof;
  const bool bundled = !ssh::linux_images().empty();
  server::MapServerOptions options{
      .root = root.generic_string(),
      .scan =
          server::disk_scanner(args.threads, args.cross, args.reader.value_or(ScanReader::walk)),
      .reveal = os::kFeatures.reveal ? server::RevealFunction(server::reveal_in_finder) : nullptr,
      .volume = server::volume_of,
      .assets = server::web_assets(),
      .port = args.port.value_or(0),
      .token = std::move(token),
      .public_origin = args.public_origin,
      .deletion = std::move(deletion),
      .estimates = {.saved_scans = server::default_saved_scans_file(),
                    .nodes = server::volume_nodes_of},
      .cache = std::move(cache),
      .rules =
          server::RuleSources{
              .builtin = rules::builtin_sources(),
              .paths = std::move(paths),
              .log = [](const std::string& line) { std::print(stderr, "maior: {}\n", line); }},
      // A server that is itself the host end of maior ssh opens no host.
      .ssh = {.enabled = local_ssh && bundled,
              .allow_delete = args.allow_delete && !args.confirm_remote,
              .confirmation = confirmation,
              .log = [](std::string_view line) { std::print(stderr, "maior: {}\n", line); },
              .install = local_ssh && bundled ? ssh::install_linux : nullptr,
              .bundle_missing = local_ssh && !bundled},
      .agent_review_enabled = pending != nullptr,
  };
  if (args.ssh_stdio) {
    os::ignore_broken_pipe();
    return server::serve_ssh_stream(std::move(options), std::cin, write_stdout_line);
  }
  auto server = server::MapServer::start(std::move(options));
  if (!server) {
    std::print(stderr, "maior: {}\n", server.error());
    return 1;
  }
  // Armed before the URL goes out: whoever reads the URL may stop the server at once.
  os::StopWatch stop_watch({});
  auto session = std::move(pending);
  if (args.desktop) {
    os::ignore_broken_pipe();
    os::stop_at_input_end();
  }
  if (session && !session->start(**server)) {
    std::print(stderr, "maior: could not start the local session\n");
    return 1;
  }
  std::jthread idle;
  if (args.background) {
    idle = std::jthread([&](std::stop_token stop) { wait_for_idle(**server, std::move(stop)); });
  }
  // The URL goes first and alone on stdout: the runner reads it from there.
  if (!args.desktop && !args.background) write_stdout_line((*server)->url());
  std::print(stderr, "maior: serving {}; Ctrl-C stops\n", to_utf8_lossy(root.generic_string()));
  if (args.exit_on_eof) {
    std::function<void(std::string_view)> on_input;
    if (channel) on_input = [channel](std::string_view piece) { channel->input(piece); };
    os::stop_at_input_end(std::move(on_input));
  }
  if (channel) {
    std::print(stderr,
               "maior: delete is on; each delete asks in a system dialog at the other end\n");
  } else if (args.allow_delete) {
    std::print(stderr, "maior: delete is on; each delete asks in a system dialog\n");
  }
  std::jthread browser;
  if (args.open) {
    browser = std::jthread([url = (*server)->url()](std::stop_token stop) {
      if (!server::open_in_browser(url, stop) && !stop.stop_requested())
        std::print(stderr, "maior: cannot open the browser; open the URL above\n");
    });
  }
  const auto stop = stop_watch.wait();
  browser.request_stop();
  idle.request_stop();
  if (idle.joinable()) idle.join();
  if (session) session->stop();
  if (!stop) {
    std::print(stderr, "maior: {}\n", error_message(stop.error()));
    return 1;
  }
  (*server)->stop();
  return 0;
}

}  // namespace maior::cli
