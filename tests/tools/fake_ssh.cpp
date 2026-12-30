// A stand-in for ssh in tests (POSIX only). It writes its arguments, one per line, to
// $FAKE_SSH_RECORD/args, its pid to $FAKE_SSH_RECORD/pid, and adds a line to
// $FAKE_SSH_RECORD/starts. $FAKE_SSH_RECORD/mode, when it exists, wins over $FAKE_SSH_MODE, which
// picks what it does:
//   run (default)  listens on the socket of `-L <socket>:127.0.0.1:<port>`, relays each connection
//                  to that TCP port, runs the last argument with sh -c (stdin and stdout are its
//                  own, HOME is $FAKE_SSH_HOME) and exits with its code
//   denied         prints "Permission denied (publickey)." and exits 255
//   hostkey        prints "Host key verification failed." and exits 255
//   refused        prints a connection error and exits 255
//   silent         prints nothing and never ends
//   stubborn       as run, but ignores SIGTERM and does not end after the command
//   orphan         as run, but first starts a process that ignores SIGTERM, holds the output
//                  open for 60 s and writes its pid to $FAKE_SSH_RECORD/orphan
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::string env(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr ? value : "";
}

void copy(int from, int to) {
  std::array<char, 16384> buffer{};
  while (true) {
    const ssize_t count = ::read(from, buffer.data(), buffer.size());
    if (count <= 0) break;
    ssize_t done = 0;
    while (done < count) {
      const ssize_t written = ::write(to, buffer.data() + done, static_cast<size_t>(count - done));
      if (written <= 0) return;
      done += written;
    }
  }
  ::shutdown(to, SHUT_WR);
}

void relay(int client, int port) {
  const int server = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(static_cast<std::uint16_t>(port));
  if (server < 0 ||
      ::connect(server, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(client);
    if (server >= 0) ::close(server);
    return;
  }
  std::thread up(copy, client, server);
  copy(server, client);
  up.join();
  ::close(client);
  ::close(server);
}

void listen_on(const std::string& path, int port) {
  const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
  // The remote command must not hold the socket.
  if (listener >= 0) ::fcntl(listener, F_SETFD, FD_CLOEXEC);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (listener < 0 || path.size() >= sizeof(address.sun_path)) std::exit(255);
  std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
  ::unlink(path.c_str());
  if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
      ::listen(listener, 16) != 0) {
    std::fprintf(stderr, "fake ssh: cannot listen on %s\n", path.c_str());
    std::exit(255);
  }
  std::thread([listener, port] {
    while (true) {
      const int client = ::accept(listener, nullptr, nullptr);
      if (client < 0) continue;
      std::thread(relay, client, port).detach();
    }
  }).detach();
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  const std::string record = env("FAKE_SSH_RECORD");
  if (!record.empty()) {
    std::ofstream out(record + "/args");
    for (const std::string& arg : args) out << arg << '\n';
    std::ofstream(record + "/pid") << ::getpid() << '\n';
    std::ofstream(record + "/starts", std::ios::app) << ::getpid() << '\n';
  }
  std::string mode = env("FAKE_SSH_MODE");
  if (std::ifstream file(record + "/mode"); !record.empty() && file) std::getline(file, mode);
  if (mode == "denied") {
    std::fprintf(stderr, "user@box: Permission denied (publickey).\n");
    return 255;
  }
  if (mode == "hostkey") {
    std::fprintf(stderr, "No ED25519 host key is known for box.\nHost key verification failed.\n");
    return 255;
  }
  if (mode == "refused") {
    std::fprintf(stderr, "ssh: connect to host box port 22: Connection refused\n");
    return 255;
  }
  if (mode == "silent") {
    while (true) ::pause();
  }
  if (mode == "stubborn") ::signal(SIGTERM, SIG_IGN);
  if (mode == "orphan") {
    const pid_t orphan = ::fork();
    if (orphan == 0) {
      ::signal(SIGTERM, SIG_IGN);
      const int null = ::open("/dev/null", O_RDONLY);
      ::dup2(null, STDIN_FILENO);
      ::sleep(60);
      ::_exit(0);
    }
    if (!record.empty()) std::ofstream(record + "/orphan") << orphan << '\n';
  }
  std::string socket;
  int port = 0;
  for (std::size_t i = 0; i + 1 < args.size(); ++i) {
    if (args[i] != "-L") continue;
    const std::string& forward = args[i + 1];
    const std::size_t middle = forward.rfind(":127.0.0.1:");
    if (middle == std::string::npos) return 255;
    socket = forward.substr(0, middle);
    port = std::atoi(forward.c_str() + middle + 11);
  }
  if (socket.empty() || args.empty()) return 255;
  const std::string home = env("FAKE_SSH_HOME");
  if (!home.empty()) ::setenv("HOME", home.c_str(), 1);
  listen_on(socket, port);
  const pid_t child = ::fork();
  if (child == 0) {
    ::execl("/bin/sh", "sh", "-c", args.back().c_str(), static_cast<char*>(nullptr));
    ::_exit(127);
  }
  int status = 0;
  while (::waitpid(child, &status, 0) < 0) {
  }
  if (mode == "stubborn") {
    while (true) ::pause();
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}
