#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#include <sys/ucred.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>

#include "scan/os.h"
#include "scan/session_io.h"
#include "util/parse_count.h"

namespace maior::os {
namespace {

using Clock = std::chrono::steady_clock;

std::uint64_t started(pid_t pid) {
#if defined(__APPLE__)
  proc_bsdinfo info{};
  constexpr auto size = static_cast<int>(sizeof(info));
  if (::proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, size) != size) return 0;
  return info.pbi_start_tvsec * 1'000'000 + info.pbi_start_tvusec;
#else
  // Field 2 (comm) may contain spaces and closing parentheses. Field 22 is
  // the start time in clock ticks since boot.
  std::ifstream input(std::format("/proc/{}/stat", pid));
  const std::string stat(std::istreambuf_iterator<char>(input), {});
  const auto end = stat.rfind(')');
  if (end == std::string::npos || end + 2 >= stat.size()) return 0;
  std::string_view rest = std::string_view(stat).substr(end + 2);
  for (int field = 3; field < 22; ++field) {
    const auto space = rest.find(' ');
    if (space == rest.npos) return 0;
    rest.remove_prefix(space + 1);
  }
  return parse_count(rest.substr(0, rest.find(' '))).value_or(0);
#endif
}

std::optional<LocalAnswer> peer(int fd) {
  pid_t pid = 0;
#if defined(__APPLE__)
  uid_t uid = 0;
  gid_t gid = 0;
  socklen_t size = sizeof(pid);
  if (::getpeereid(fd, &uid, &gid) != 0 || uid != ::geteuid() ||
      ::getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &size) != 0)
    return std::nullopt;
#else
  ucred credentials{};
  socklen_t size = sizeof(credentials);
  if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0 ||
      credentials.uid != ::geteuid())
    return std::nullopt;
  pid = credentials.pid;
#endif
  if (pid <= 0) return std::nullopt;
  const auto birth = started(pid);
  if (birth == 0) return std::nullopt;
  return LocalAnswer{.pid = pid, .started = birth};
}

std::expected<std::string, std::error_code> directory(std::string_view space, bool create) {
  if (::geteuid() == 0 || ::getuid() != ::geteuid())
    return std::unexpected(std::make_error_code(std::errc::permission_denied));
  const auto dir = std::format("/tmp/maior-{}-{}", ::geteuid(), space);
  if (create && ::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST)
    return std::unexpected(last_error());
  struct stat info{};
  if (::lstat(dir.c_str(), &info) != 0) return std::unexpected(last_error());
  if (!S_ISDIR(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 077) != 0)
    return std::unexpected(std::make_error_code(std::errc::permission_denied));
  return dir;
}

bool configure(int fd) {
#if defined(__APPLE__)
  const int no_pipe = 1;
  if (::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_pipe, sizeof(no_pipe)) != 0) return false;
#endif
  return ::fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && ::fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
}

std::optional<sockaddr_un> address(const std::string& path) {
  sockaddr_un result{};
  if (path.size() >= sizeof(result.sun_path)) return std::nullopt;
  result.sun_family = AF_UNIX;
#if defined(__APPLE__)
  result.sun_len = sizeof(result);
#endif
  std::memcpy(result.sun_path, path.c_str(), path.size() + 1);
  return result;
}

class Socket final : public LocalWire {
 public:
  Socket(int fd, std::stop_token stop) : fd_(fd), stop_(std::move(stop)) {}

 private:
  bool transfer(char* buffer, std::size_t size, bool writing) override {
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    while (size != 0 && !stop_.stop_requested() && Clock::now() < deadline) {
      pollfd wait{.fd = fd_, .events = static_cast<short>(writing ? POLLOUT : POLLIN)};
      const auto ready = retry_eintr([&] { return ::poll(&wait, 1, 100); });
      if (!ready) return false;
      if (*ready == 0) continue;
      const auto count =
          writing ? ::send(fd_, buffer, size, MSG_NOSIGNAL) : ::recv(fd_, buffer, size, 0);
      if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
      if (count <= 0) return false;
      size -= static_cast<std::size_t>(count);
      buffer += count;
    }
    return size == 0;
  }

  int fd_;
  std::stop_token stop_;
};

}  // namespace

bool desktop_pipes() {
  struct stat input{}, output{};
  return ::fstat(STDIN_FILENO, &input) == 0 && ::fstat(STDOUT_FILENO, &output) == 0 &&
         S_ISFIFO(input.st_mode) && S_ISFIFO(output.st_mode);
}

std::string_view desktop_binary() {
#if defined(__APPLE__)
  if (std::getenv("SSH_CONNECTION")) return {};
  return "AtlasMaior";
#else
  const char* display = std::getenv("DISPLAY");
  const char* wayland = std::getenv("WAYLAND_DISPLAY");
  if ((!display || !*display) && (!wayland || !*wayland)) return {};
  return "atlas-maior";
#endif
}

std::uint64_t local_start_time() {
  if (::getuid() != ::geteuid() || ::getgid() != ::getegid() || ::geteuid() == 0) return 0;
  return started(::getpid());
}

std::expected<std::vector<std::string>, std::error_code> local_names(std::string_view space) {
  std::vector<std::string> names;
  const auto dir = directory(space, false);
  if (!dir) {
    if (dir.error() == std::errc::no_such_file_or_directory) return names;
    return std::unexpected(dir.error());
  }
  std::error_code error;
  for (std::filesystem::directory_iterator it(*dir, error), end; !error && it != end;
       it.increment(error)) {
    const auto name = it->path().filename().string();
    if (name.ends_with(".sock")) names.push_back(name.substr(0, name.size() - 5));
  }
  if (error) return std::unexpected(error);
  return names;
}

std::expected<LocalPort, std::error_code> bind_local(std::string_view space, std::string_view name,
                                                     bool concurrent) {
  const auto dir = directory(space, true);
  if (!dir) return std::unexpected(dir.error());
  const auto base = *dir + '/' + std::string(name);
  // Only the exclusive lock holder can replace a socket left by a crash.
  Fd lock(::open((base + ".lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK,
                 0600));
  if (lock.get() < 0) return std::unexpected(last_error());
  struct stat info{};
  if (::fstat(lock.get(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() ||
      info.st_nlink != 1 || (info.st_mode & 077) != 0)
    return std::unexpected(std::make_error_code(std::errc::permission_denied));
  if (::flock(lock.get(), LOCK_EX | LOCK_NB) != 0) {
    if (errno == EWOULDBLOCK)
      return std::unexpected(std::make_error_code(std::errc::address_in_use));
    return std::unexpected(last_error());
  }
  const auto path = base + ".sock";
  const auto pending = base + ".bind";
  const auto addr = address(pending);
  if (!addr) return std::unexpected(std::make_error_code(std::errc::filename_too_long));
  for (const auto* stale : {path.c_str(), pending.c_str()}) {
    if (::lstat(stale, &info) != 0) {
      if (errno == ENOENT) continue;
      return std::unexpected(last_error());
    }
    if (!S_ISSOCK(info.st_mode) || info.st_uid != ::geteuid())
      return std::unexpected(std::make_error_code(std::errc::permission_denied));
    if (::unlink(stale) != 0) return std::unexpected(last_error());
  }
  Fd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (fd.get() < 0 || !configure(fd.get())) return std::unexpected(last_error());
  Fd second;
  if (concurrent) {
    second = Fd(::fcntl(fd.get(), F_DUPFD_CLOEXEC, 0));
    if (second.get() < 0) return std::unexpected(last_error());
  }
  if (::bind(fd.get(), reinterpret_cast<const sockaddr*>(&*addr), sizeof(*addr)) != 0)
    return std::unexpected(last_error());
  // bind creates the socket with the process umask. A second opener must never see it
  // before the owner-only permissions and the listener are both in place.
  if (::chmod(pending.c_str(), 0600) != 0 || ::listen(fd.get(), 16) != 0 ||
      ::rename(pending.c_str(), path.c_str()) != 0) {
    const auto error = last_error();
    ::unlink(pending.c_str());
    return std::unexpected(error);
  }
  return LocalPort{.endpoint = std::move(fd),
                   .second = std::move(second),
                   .lock = std::move(lock),
                   .path = path};
}

void listen_local(const Fd& endpoint, std::stop_token stop,
                  FunctionRef<std::string(std::string_view)> respond) {
  while (!stop.stop_requested()) {
    pollfd wait{.fd = endpoint.get(), .events = POLLIN};
    const auto ready = retry_eintr([&] { return ::poll(&wait, 1, 100); });
    if (!ready) return;
    if (*ready == 0) continue;
    Fd fd(::accept(endpoint.get(), nullptr, nullptr));
    if (fd.get() < 0 || !configure(fd.get()) || !peer(fd.get())) continue;
    Socket socket(fd.get(), stop);
    if (const auto request = socket.receive(kMaxLocalRequest)) {
      (void)socket.send(respond(*request), kMaxLocalAnswer);
    }
  }
}

void close_local(LocalPort& port) {
  port.second = Fd();
  port.endpoint = Fd();
  if (!port.path.empty()) ::unlink(port.path.c_str());
  port.lock = Fd();
}

std::expected<LocalAnswer, std::error_code> ask_local(std::string_view space, std::string_view name,
                                                      std::string_view request, int expected_pid,
                                                      std::uint64_t expected_start) {
  const auto dir = directory(space, false);
  if (!dir) return std::unexpected(dir.error());
  const auto path = std::format("{}/{}.sock", *dir, name);
  struct stat info{};
  if (::lstat(path.c_str(), &info) != 0) return std::unexpected(last_error());
  if (!S_ISSOCK(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 077) != 0)
    return std::unexpected(std::make_error_code(std::errc::permission_denied));
  const auto addr = address(path);
  if (!addr) return std::unexpected(std::make_error_code(std::errc::filename_too_long));
  Fd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (fd.get() < 0 || !configure(fd.get())) return std::unexpected(last_error());
  if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&*addr), sizeof(*addr)) != 0) {
    if (errno == ECONNREFUSED)
      return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    return std::unexpected(last_error());
  }
  auto identity = peer(fd.get());
  if (!identity) return std::unexpected(std::make_error_code(std::errc::permission_denied));
  if (expected_pid && (identity->pid != expected_pid || identity->started != expected_start))
    return std::unexpected(std::make_error_code(std::errc::no_such_process));
  Socket socket(fd.get(), {});
  if (!socket.send(request, kMaxLocalRequest))
    return std::unexpected(std::make_error_code(std::errc::io_error));
  identity->body = socket.receive(kMaxLocalAnswer);
  return std::move(*identity);
}

}  // namespace maior::os
