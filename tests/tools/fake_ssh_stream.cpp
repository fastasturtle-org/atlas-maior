// Stand-in for Windows OpenSSH. Never opens a network connection or a dialog.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "scan/os.h"
#include "server/map_server.h"
#include "server/ssh_stream.h"
#include "server/system.h"
#include "ssh/remote_command.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json_value.h"

namespace {
using namespace maior;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void send(std::string_view text) {
  const auto line = std::string(text) + '\n';
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

int run(const fs::path& home, std::string_view program, const std::string& host,
        std::string_view command) {
  const auto record = home / host;
  fs::create_directories(record);
  test::write_text(record / "pid", std::to_string(os::process_id()));
  if (host == "missing") return ssh::kRemoteMissing;
  if (host == "fresh" && !fs::exists(record / "installed")) return ssh::kRemoteMissing;
  if (host == "version") return ssh::kRemoteOtherVersion;
  if (host == "old") {
    std::fputs("unexpected argument '--ssh-stdio'\n", stderr);
    return 2;
  }
  std::fputs("http://127.0.0.1:8080/#token=remote-sentinel\n", stderr);
  if (host == "auth") {
    std::fputs("Permission denied (publickey).\n", stderr);
    return 255;
  }
  if (host == "key") {
    std::fputs("Host key verification failed.\n", stderr);
    return 255;
  }
  if (host == "unreachable") return 255;
  if (host == "slow") {
    std::this_thread::sleep_for(10s);
    return 0;
  }
  send("Login banner with remote-sentinel");
  if (host == "tree" || host == "east" || host == "west") {
    const auto root = record / "files";
    if (!fs::is_directory(root) || fs::canonical(root).parent_path() != fs::canonical(record) ||
        fs::canonical(record).parent_path() != fs::canonical(home))
      return 4;
    server::MapServerOptions options{.root = root.generic_string(),
                                     .scan = server::disk_scanner(2)};
    if (command.contains("--allow-delete")) {
      if (host == "tree" || test::read_text(record / "test-only") != "synthetic") return 4;
      options.deletion = server::DeleteOptions{.home = record.generic_string()};
    }
    std::jthread disconnect;
    if (host == "east" && !fs::exists(record / "disconnect")) {
      disconnect = std::jthread([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
          if (fs::exists(record / "disconnect")) std::_Exit(42);
          std::this_thread::sleep_for(10ms);
        }
      });
    }
    return server::serve_ssh_stream(std::move(options), std::cin, send);
  }

  std::string line;
  if (!std::getline(std::cin, line) || !line.starts_with(server::stream::kHello)) return 3;
  const auto nonce = line.substr(server::stream::kHello.size());
  if (host == "wrong") {
    send(server::stream::greeting("not-the-challenge", false));
    return 3;
  }
  const bool deleting = command.contains("--allow-delete");
  send(server::stream::greeting(nonce, deleting));
  std::string saved;
  while (std::getline(std::cin, line)) {
    if (!line.starts_with("maior-call ") || line.contains("local-sentinel")) return 5;
    const auto json = parse_json(line.substr(11));
    if (!json) return 6;
    JsonFields fields(&*json);
    const auto id = fields.count("id");
    const auto route = fields.text("route");
    const auto method = fields.text("method");
    if (!fields.ok()) return 7;
    const auto prefix = std::format("maior-reply {} 200 - ", id);
    if (method == "POST") {
      std::ofstream(record / "writes", std::ios::app) << route << '\n';
      if (host == "drop") return 0;
    }
    if (route == "status") {
      send(
          prefix +
          std::format(
              R"({{"state":"ready","root_path":"/remote","delete_enabled":{},"ssh_sources":false}})",
              deleting));
      if (host == "hold") {
        const std::vector<std::string> argv{std::string(program), "descendant"};
        if (!os::spawn(argv, os::Output::inherit, os::Output::inherit)) return 8;
      }
      if (host == "hold" || host == "full") {
        std::this_thread::sleep_for(10s);
        return 0;
      }
    } else if (host == "reverse") {
      const auto reply = prefix + std::format(R"({{"route":"{}"}})", route);
      if (saved.empty()) {
        saved = reply;
      } else {
        send(reply);
        send(saved);
        saved.clear();
      }
    } else if (host == "expired") {
      if (route == "delete") {
        saved = std::format("maior-event {} ", id);
        send(std::format(R"(maior-reply {} 202 - {{"started":true}})", id));
        send(
            saved +
            R"(maior-confirm 0123456789abcdef {"kind":"item","path":"/remote/test","dir":false,"allocated":1,"files":1})");
      } else {
        send(saved + "maior-confirm-end 0123456789abcdef");
        send(prefix + "{}");
      }
    } else if (host == "invalid") {
      send("maior-reply 9999 200 - {}");
    } else if (host == "forged" || host == "stale" || host == "mismatch") {
      if (route == "delete" || route == "set/delete")
        send(std::format(R"(maior-reply {} 202 - {{"started":true}})", id));
      send(std::format("maior-event {} maior-confirm 0123456789abcdef ",
                       host == "stale" ? id + 1 : id) +
           R"({"kind":"item","path":"/remote/test","dir":false,"allocated":1,"files":1})");
    } else {
      send(prefix + "{}");
    }
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  test::require_test_home();
  const auto home = fs::canonical(std::getenv("HOME"));
  if (home.parent_path() != fs::canonical(fs::temp_directory_path()) ||
      !home.filename().string().starts_with("maior-test-") ||
      !fs::is_regular_file(home / "stream-test"))
    return 2;
  if (argc == 2 && std::string_view(argv[1]) == "descendant") {
    test::write_text(home / "descendant", std::to_string(os::process_id()));
    std::this_thread::sleep_for(10s);
    return 0;
  }
  if (argc < 4 || std::string_view(argv[argc - 3]) != "--") return 2;
  const std::string host(argv[argc - 2]);
  if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos)
    return 2;
  std::string args;
  for (int i = 1; i < argc; ++i) {
    // Test the SSH option itself. The remote shell also uses "test -L" for links.
    if (i < argc - 3 && std::string_view(argv[i]).starts_with("-L")) return 2;
    args += std::string(argv[i]) + ' ';
  }
  if (args.contains("token") || args.contains("local-sentinel") || args.contains("--port ") ||
      !args.contains("StrictHostKeyChecking=yes") || !args.contains("ForwardAgent=no") ||
      !args.contains("ClearAllForwardings=yes") || !args.contains("--ssh-stdio") ||
      args.contains("--allow-delete") != args.contains("--confirm-remote"))
    return 2;
  return run(home, argv[0], host, argv[argc - 1]);
}
