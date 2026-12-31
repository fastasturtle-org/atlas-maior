#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <memory>
#include <new>
#include <thread>

#include "scan/os.h"

namespace maior::os {
namespace {

constexpr int kDirFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;

#ifdef EFTYPE
constexpr int kNotRegular = EFTYPE;
#else
constexpr int kNotRegular = EINVAL;
#endif

std::error_code errno_code(int value) { return {value, std::generic_category()}; }

}  // namespace

EntryBuffer::EntryBuffer(std::size_t size)
    : words_((std::max<std::size_t>(size, 4096) + 7) / sizeof(std::uint64_t)) {}

std::span<std::byte> EntryBuffer::bytes() { return std::as_writable_bytes(std::span(words_)); }

std::expected<Dir, std::error_code> Dir::open(const std::filesystem::path& path) {
  if (path.native().find('\0') != std::string::npos) return std::unexpected(errno_code(EINVAL));
  return retry_eintr([&] { return ::open(path.c_str(), kDirFlags); }).transform([](int fd) {
    return Dir(Fd(fd));
  });
}

std::expected<Dir, std::error_code> Dir::open_at(const char* name) const {
  return retry_eintr([&] { return ::openat(fd_.get(), name, kDirFlags | O_NOFOLLOW); })
      .transform([](int fd) { return Dir(Fd(fd)); });
}

std::expected<std::string, std::error_code> Dir::read_head_at(const char* name, std::size_t max,
                                                              std::int32_t dev) const {
  struct stat before{};
  if (::fstatat(fd_.get(), name, &before, AT_SYMLINK_NOFOLLOW) != 0) {
    return std::unexpected(last_error());
  }
  if (!S_ISREG(before.st_mode)) return std::unexpected(errno_code(kNotRegular));
  if (static_cast<std::int32_t>(before.st_dev) != dev) return std::unexpected(errno_code(EXDEV));
  const auto opened = retry_eintr(
      [&] { return ::openat(fd_.get(), name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); });
  if (!opened) return std::unexpected(opened.error());
  const Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) return std::unexpected(last_error());
  if (!S_ISREG(st.st_mode) || st.st_dev != before.st_dev || st.st_ino != before.st_ino) {
    return std::unexpected(errno_code(kNotRegular));
  }
  std::string text(max, '\0');
  std::size_t got = 0;
  while (got < max) {
    const auto n = retry_eintr([&] { return ::read(fd.get(), text.data() + got, max - got); });
    if (!n) return std::unexpected(n.error());
    if (*n == 0) break;
    got += static_cast<std::size_t>(*n);
  }
  text.resize(got);
  return text;
}

namespace {

Kind kind_of(int type) {
  switch (type) {
    case DT_DIR:
      return Kind::dir;
    case DT_LNK:
      return Kind::symlink;
    case DT_REG:
      return Kind::file;
    default:
      return Kind::other;
  }
}

struct CloseDir {
  void operator()(DIR* dir) const { ::closedir(dir); }
};
using DirStream = std::unique_ptr<DIR, CloseDir>;

// A stream of its own on a copy of the descriptor; closedir closes the copy.
std::expected<DirStream, std::error_code> stream_of(int fd) {
  const auto copy = retry_eintr([&] { return ::fcntl(fd, F_DUPFD_CLOEXEC, 0); });
  if (!copy) return std::unexpected(copy.error());
  DIR* dir = ::fdopendir(*copy);
  if (dir == nullptr) {
    const auto error = last_error();
    ::close(*copy);
    return std::unexpected(error);
  }
  ::rewinddir(dir);
  return DirStream(dir);
}

}  // namespace

std::expected<void, std::error_code> Dir::read_names(
    std::size_t limit, FunctionRef<bool(std::string_view, Kind)> callback) const {
  auto stream = stream_of(fd_.get());
  if (!stream) return std::unexpected(stream.error());
  for (std::size_t count = 0; count < limit;) {
    errno = 0;
    const dirent* entry = ::readdir(stream->get());
    if (entry == nullptr) {
      if (errno != 0) return std::unexpected(last_error());
      return {};
    }
    const std::string_view name(entry->d_name);
    if (name == "." || name == "..") continue;
    Kind kind = kind_of(entry->d_type);
    if (entry->d_type == DT_UNKNOWN) {
      struct stat st{};
      if (::fstatat(fd_.get(), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
      kind = S_ISDIR(st.st_mode)   ? Kind::dir
             : S_ISLNK(st.st_mode) ? Kind::symlink
             : S_ISREG(st.st_mode) ? Kind::file
                                   : Kind::other;
    }
    if (!callback(name, kind)) return {};
    ++count;
  }
  return {};
}

std::expected<void, std::error_code> Dir::remove_at(const std::string& name, bool dir) const {
  if (name.find('\0') != std::string::npos) return std::unexpected(errno_code(EINVAL));
  const auto result =
      retry_eintr([&] { return ::unlinkat(fd_.get(), name.c_str(), dir ? AT_REMOVEDIR : 0); });
  if (!result) return std::unexpected(result.error());
  return {};
}

std::expected<OwnerWrite, std::error_code> Dir::add_owner_write() const {
  struct stat st{};
  if (const auto stat = retry_eintr([&] { return ::fstat(fd_.get(), &st); }); !stat) {
    return std::unexpected(stat.error());
  }
  if (!S_ISDIR(st.st_mode)) return std::unexpected(errno_code(ENOTDIR));
  if (st.st_uid != ::geteuid()) return OwnerWrite{};
  constexpr mode_t kBits = S_IWUSR | S_IXUSR;
  const mode_t mode = st.st_mode & 07777;
  if ((mode & kBits) == kBits) return OwnerWrite{.own = true};
  if (const auto changed = retry_eintr([&] { return ::fchmod(fd_.get(), mode | kBits); });
      !changed) {
    return std::unexpected(changed.error());
  }
  return OwnerWrite{.own = true, .old_mode = static_cast<unsigned>(mode)};
}

std::expected<void, std::error_code> Dir::set_mode(unsigned mode) const {
  const auto result =
      retry_eintr([&] { return ::fchmod(fd_.get(), static_cast<mode_t>(mode & 07777)); });
  if (!result) return std::unexpected(result.error());
  return {};
}

std::optional<FileIdentity> identity_of(const std::string& path) {
  struct stat st{};
  if (path.find('\0') != std::string::npos) return std::nullopt;
  if (!retry_eintr([&] { return ::stat(path.c_str(), &st); })) return std::nullopt;
  return FileIdentity{.dev = static_cast<std::int32_t>(st.st_dev), .file_id = st.st_ino};
}

std::optional<std::string> home_directory() {
  passwd entry{};
  passwd* found = nullptr;
  std::array<char, 4096> buffer{};
  if (::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) != 0 ||
      found == nullptr || found->pw_dir == nullptr || *found->pw_dir == '\0') {
    return std::nullopt;
  }
  return std::string(found->pw_dir);
}

std::expected<std::string, std::error_code> read_all(const Fd& fd) {
  std::string text;
  std::array<char, 16 * 1024> chunk{};
  while (true) {
    const auto count = retry_eintr([&] { return ::read(fd.get(), chunk.data(), chunk.size()); });
    if (!count) return std::unexpected(count.error());
    if (*count == 0) return text;
    text.append(chunk.data(), static_cast<std::size_t>(*count));
  }
}

std::expected<std::size_t, std::error_code> read_some(const Fd& fd, std::span<char> buffer) {
  const auto count = retry_eintr([&] { return ::read(fd.get(), buffer.data(), buffer.size()); });
  if (!count) return std::unexpected(count.error());
  return static_cast<std::size_t>(*count);
}

std::expected<std::size_t, std::error_code> read_some(const Fd& fd, std::span<char> buffer,
                                                      std::stop_token stop) {
  if (stop.stop_requested()) return 0;
  // Closing `fd` from the stopping thread could hit a reused descriptor; a wake pipe of each call
  // cannot. The callers read a few lines, so the two extra descriptors cost nothing.
  std::array<int, 2> ends{};
  if (::pipe(ends.data()) != 0) return std::unexpected(last_error());
  const Fd wake_read(ends[0]);
  const Fd wake_write(ends[1]);
  ::fcntl(ends[0], F_SETFD, FD_CLOEXEC);
  ::fcntl(ends[1], F_SETFD, FD_CLOEXEC);
  // Declared after the pipe: its destructor waits for a running callback.
  const std::stop_callback on_stop(stop, [&] { (void)!::write(wake_write.get(), "x", 1); });
  std::array<pollfd, 2> fds{pollfd{.fd = fd.get(), .events = POLLIN, .revents = 0},
                            pollfd{.fd = wake_read.get(), .events = POLLIN, .revents = 0}};
  while (::poll(fds.data(), fds.size(), -1) < 0) {
    if (errno != EINTR) return std::unexpected(last_error());
  }
  if (fds[0].revents != 0) return read_some(fd, buffer);
  return 0;
}

std::expected<CommandOutput, std::error_code> run_command(std::span<const std::string> argv,
                                                          Output err) {
  auto child = spawn(argv, Output::capture, err);
  if (!child) return std::unexpected(child.error());
  auto text = read_all(child->output);
  auto status = wait_child(child->pid);
  if (!text) return std::unexpected(text.error());
  if (!status) return std::unexpected(status.error());
  return CommandOutput{.status = *status, .text = std::move(*text)};
}

bool process_alive(int pid) {
  if (pid <= 0) return false;
  return ::kill(pid, 0) == 0 || errno == EPERM;
}

bool child_exited(int pid, std::chrono::milliseconds timeout) {
  // WNOWAIT leaves the status (and the pid) for the owner's single wait_child call.
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (true) {
    siginfo_t info{};
    const auto result = retry_eintr([&] {
      return ::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT);
    });
    if (!result) return result.error() == std::errc::no_child_process;
    if (info.si_pid == pid) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

std::expected<void, std::error_code> terminate(int pid) {
  if (pid <= 0) return std::unexpected(errno_code(EINVAL));
  if (::kill(pid, SIGTERM) != 0) return std::unexpected(last_error());
  return {};
}

std::expected<void, std::error_code> kill_process(int pid) {
  if (pid <= 0) return std::unexpected(errno_code(EINVAL));
  if (::kill(pid, SIGKILL) != 0) return std::unexpected(last_error());
  return {};
}

std::expected<StopEvent, std::error_code> wait_for_stop(std::span<const int> pids) {
  StopWatch watch(pids);
  return watch.wait();
}

bool ssh_stream_handles() {
  const auto stream = [](int fd) {
    struct stat status{};
    return ::fstat(fd, &status) == 0 && (S_ISFIFO(status.st_mode) || S_ISSOCK(status.st_mode));
  };
  return stream(STDIN_FILENO) && stream(STDOUT_FILENO);
}

void stop_at_input_end(std::function<void(std::string_view)> on_input) {
  std::thread([on_input = std::move(on_input)] {
    std::array<char, 4096> chunk{};
    while (true) {
      const auto count =
          retry_eintr([&] { return ::read(STDIN_FILENO, chunk.data(), chunk.size()); });
      if (!count || *count == 0) break;
      if (on_input) on_input(std::string_view(chunk.data(), static_cast<std::size_t>(*count)));
    }
    if (on_input) on_input({});
    ::kill(::getpid(), SIGTERM);
  }).detach();
}

void ignore_broken_pipe() { ::signal(SIGPIPE, SIG_IGN); }

std::expected<std::uint16_t, std::error_code> free_local_port() {
  const auto opened = retry_eintr([] { return ::socket(AF_INET, SOCK_STREAM, 0); });
  if (!opened) return std::unexpected(opened.error());
  const Fd socket(*opened);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  if (::bind(socket.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
    return std::unexpected(last_error());
  }
  socklen_t size = sizeof(address);
  if (::getsockname(socket.get(), reinterpret_cast<sockaddr*>(&address), &size) != 0) {
    return std::unexpected(last_error());
  }
  return ntohs(address.sin_port);
}

std::tm local_time(std::time_t time) {
  std::tm parts{};
  ::localtime_r(&time, &parts);
  return parts;
}

int process_id() { return ::getpid(); }

unsigned user_id() { return ::getuid(); }

// write() may take only a part of the text.
std::expected<void, std::error_code> write_all(const Fd& fd, std::string_view text) {
  while (!text.empty()) {
    const auto written = retry_eintr([&] { return ::write(fd.get(), text.data(), text.size()); });
    if (!written) return std::unexpected(written.error());
    if (!*written) return std::unexpected(errno_code(EIO));
    text.remove_prefix(static_cast<std::size_t>(*written));
  }
  return {};
}

namespace {}  // namespace

std::expected<void, std::error_code> write_new_file(const std::filesystem::path& path,
                                                    std::string_view text, unsigned mode) {
  const auto opened = retry_eintr([&] {
    return ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, static_cast<mode_t>(mode));
  });
  if (!opened) return std::unexpected(opened.error());
  return write_all(Fd(*opened), text);
}

namespace {

std::expected<std::string, std::error_code> read_user_file(const std::filesystem::path& path,
                                                           std::size_t max_size,
                                                           mode_t refused_bits) {
  const auto opened = retry_eintr(
      [&] { return ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); });
  if (!opened) return std::unexpected(opened.error());
  const Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) return std::unexpected(last_error());
  if (!S_ISREG(st.st_mode)) return std::unexpected(errno_code(kNotRegular));
  if (st.st_uid != ::getuid() || (st.st_mode & refused_bits) != 0) {
    return std::unexpected(errno_code(EPERM));
  }
  if (st.st_size < 0 || static_cast<std::uint64_t>(st.st_size) > max_size) {
    return std::unexpected(errno_code(EFBIG));
  }
  auto text = read_all(fd);
  if (text && text->size() > max_size) return std::unexpected(errno_code(EFBIG));
  return text;
}

}  // namespace

std::expected<std::string, std::error_code> read_private_file(const std::filesystem::path& path,
                                                              std::size_t max_size) {
  return read_user_file(path, max_size, 077);
}

std::expected<Fd, std::error_code> lock_private_file(const std::filesystem::path& path, bool wait) {
  const auto opened = retry_eintr([&] {
    return ::open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC,
                  static_cast<mode_t>(0600));
  });
  if (!opened) return std::unexpected(opened.error());
  Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) return std::unexpected(last_error());
  if (!S_ISREG(st.st_mode) || st.st_uid != ::getuid() || (st.st_mode & 077) != 0 ||
      st.st_nlink != 1) {
    return std::unexpected(errno_code(EPERM));
  }
  const auto locked =
      retry_eintr([&] { return ::flock(fd.get(), wait ? LOCK_EX : LOCK_EX | LOCK_NB); });
  if (!locked) return std::unexpected(locked.error());
  return fd;
}

std::expected<std::string, std::error_code> read_own_file(const std::filesystem::path& path,
                                                          std::size_t max_size) {
  return read_user_file(path, max_size, 022);
}

namespace {

std::expected<Fd, std::error_code> open_private_log(const std::filesystem::path& path,
                                                    std::uint64_t& size) {
  const auto opened = retry_eintr([&] {
    return ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC,
                  static_cast<mode_t>(0600));
  });
  if (!opened) return std::unexpected(opened.error());
  Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) return std::unexpected(last_error());
  if (!S_ISREG(st.st_mode)) return std::unexpected(errno_code(kNotRegular));
  if (st.st_uid != ::getuid() || (st.st_mode & 077) != 0) return std::unexpected(errno_code(EPERM));
  size = static_cast<std::uint64_t>(std::max<off_t>(st.st_size, 0));
  return fd;
}

}  // namespace

std::expected<void, std::error_code> append_private_file(const std::filesystem::path& path,
                                                         std::string_view text,
                                                         std::uint64_t max_size) {
  std::uint64_t size = 0;
  auto fd = open_private_log(path, size);
  if (!fd) return std::unexpected(fd.error());
  if (size >= max_size) {
    std::filesystem::path old = path;
    old += ".1";
    if (::rename(path.c_str(), old.c_str()) != 0) return std::unexpected(last_error());
    fd = open_private_log(path, size);
    if (!fd) return std::unexpected(fd.error());
  }
  return write_all(*fd, text);
}

namespace {

std::expected<Fd, std::error_code> private_parent(const std::filesystem::path& path) {
  const auto dir = path.parent_path();
  const auto opened = retry_eintr([&] { return ::open(dir.c_str(), kDirFlags | O_NOFOLLOW); });
  if (!opened) return std::unexpected(opened.error());
  Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) return std::unexpected(last_error());
  if (st.st_uid != ::getuid() || (st.st_mode & 0777) != 0700)
    return std::unexpected(errno_code(EPERM));
  return fd;
}

std::expected<void, std::error_code> replace_at(int parent, const std::filesystem::path& path,
                                                std::span<const std::string_view> parts,
                                                unsigned mode) {
  std::filesystem::path temp = path;
  temp += std::format(".{}.tmp", ::getpid());
  ::unlinkat(parent, temp.c_str(), 0);
  const auto opened = retry_eintr([&] {
    return ::openat(parent, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                    static_cast<mode_t>(mode));
  });
  if (!opened) return std::unexpected(opened.error());
  std::error_code error;
  {
    const Fd fd(*opened);
    if (::fchmod(fd.get(), static_cast<mode_t>(mode)) != 0) {
      error = last_error();
    } else {
      for (auto part : parts) {
        if (auto written = write_all(fd, part); !written) {
          error = written.error();
          break;
        }
      }
    }
  }
  if (!error && ::renameat(parent, temp.c_str(), parent, path.c_str()) != 0) error = last_error();
  if (error) {
    ::unlinkat(parent, temp.c_str(), 0);
    return std::unexpected(error);
  }
  return {};
}

}  // namespace

std::expected<void, std::error_code> replace_file(const std::filesystem::path& path,
                                                  std::string_view text, unsigned mode) {
  return replace_at(AT_FDCWD, path, {&text, 1}, mode);
}

bool replace_private_file(const std::filesystem::path& path,
                          std::span<const std::string_view> parts) {
  const auto dir = private_parent(path);
  return dir && replace_at(dir->get(), path.filename(), parts, 0600);
}

bool forget_private_file(const std::filesystem::path& path) {
  const auto dir = private_parent(path);
  if (!dir) return dir.error() == std::errc::no_such_file_or_directory;
  return ::unlinkat(dir->get(), path.filename().c_str(), 0) == 0 || errno == ENOENT;
}

bool remove_private_files(const std::filesystem::path& dir,
                          FunctionRef<bool(std::string_view)> take) {
  const auto opened = retry_eintr([&] { return ::open(dir.c_str(), kDirFlags | O_NOFOLLOW); });
  if (!opened) return opened.error() == std::errc::no_such_file_or_directory;
  const Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0 || st.st_uid != ::getuid() || (st.st_mode & 0777) != 0700) {
    return false;
  }
  auto stream = stream_of(fd.get());
  if (!stream) return false;
  std::vector<std::string> names;
  while (const dirent* entry = ::readdir(stream->get())) {
    const std::string_view name(entry->d_name);
    if (name != "." && name != ".." && take(name)) names.emplace_back(name);
  }
  bool done = true;
  for (const std::string& name : names) {
    struct stat item{};
    if (::fstatat(fd.get(), name.c_str(), &item, AT_SYMLINK_NOFOLLOW) != 0 ||
        S_ISDIR(item.st_mode)) {
      continue;
    }
    if (::unlinkat(fd.get(), name.c_str(), 0) != 0 && errno != ENOENT) done = false;
  }
  return done;
}

std::expected<void, std::error_code> own_private_dir(const std::filesystem::path& dir) {
  if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return std::unexpected(last_error());
  const auto opened = retry_eintr([&] { return ::open(dir.c_str(), kDirFlags | O_NOFOLLOW); });
  if (!opened) return std::unexpected(opened.error());
  const Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) return std::unexpected(last_error());
  if (!S_ISDIR(st.st_mode) || st.st_uid != ::getuid()) return std::unexpected(errno_code(EPERM));
  if ((st.st_mode & 07777) != 0700 && ::fchmod(fd.get(), 0700) != 0) {
    return std::unexpected(last_error());
  }
  return {};
}

std::optional<PrivateInput> open_private_input(const std::filesystem::path& path) {
  const auto dir = private_parent(path);
  if (!dir) return std::nullopt;
  const auto name = path.filename();
  const auto opened = retry_eintr([&] {
    return ::openat(dir->get(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  });
  if (!opened) return std::nullopt;
  Fd fd(*opened);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::getuid() ||
      (st.st_mode & 07777) != 0600 || st.st_nlink != 1 || st.st_size < 0)
    return std::nullopt;
  return PrivateInput{std::move(fd), static_cast<std::uint64_t>(st.st_size)};
}

bool read_exact(const Fd& fd, std::span<std::byte> bytes) {
  while (!bytes.empty()) {
    const auto got = retry_eintr([&] { return ::read(fd.get(), bytes.data(), bytes.size()); });
    if (!got || *got == 0) return false;
    bytes = bytes.subspan(static_cast<std::size_t>(*got));
  }
  return true;
}

namespace {

class PageMemory final : public std::pmr::memory_resource {
 private:
  static constexpr std::size_t kSmall = 256 * 1024;

  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    if (bytes < kSmall) return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    void* block = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (block == MAP_FAILED) throw std::bad_alloc();
    return block;
  }

  void do_deallocate(void* block, std::size_t bytes, std::size_t alignment) override {
    if (bytes < kSmall) {
      std::pmr::new_delete_resource()->deallocate(block, bytes, alignment);
    } else {
      munmap(block, bytes);
    }
  }

  [[nodiscard]] bool do_is_equal(const memory_resource& other) const noexcept override {
    return this == &other;
  }
};

}  // namespace

std::pmr::memory_resource* page_memory() {
  static PageMemory memory;
  return &memory;
}

}  // namespace maior::os
