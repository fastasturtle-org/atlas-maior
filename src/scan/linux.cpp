#include <dirent.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>

#include "scan/posix.h"
#include "scan/statx_mount.h"
#include "util/saturate.h"

namespace maior::os {
namespace {

constexpr unsigned kStatxMask = STATX_BASIC_STATS | STATX_BTIME | STATX_MNT_ID;
constexpr int kStatxFlags = AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC | AT_NO_AUTOMOUNT;

static_assert(STATX_ATTR_MOUNT_ROOT == kStatxAttrMountRoot);

// Said once per process: without the bit a bind mount of the same file system is entered.
void note_no_mount_root() {
  static std::once_flag once;
  std::call_once(once, [] {
    std::fputs(
        "maior: this kernel does not report mount roots (statx, Linux 5.8 and later); only a "
        "change of device stops the scan, so a bind mount of the same file system is entered\n",
        stderr);
  });
}

std::int32_t device_of(std::uint32_t major, std::uint32_t minor) {
  return static_cast<std::int32_t>(makedev(major, minor));
}

Entry entry_of(const struct statx& st) {
  const Kind kind = kind_of_mode(st.stx_mode);
  const bool dir = kind == Kind::dir;
  const std::optional<bool> mount_root =
      statx_mount_root(st.stx_attributes_mask, st.stx_attributes);
  if (!mount_root) note_no_mount_root();
  return Entry{
      .kind = kind,
      .dev = device_of(st.stx_dev_major, st.stx_dev_minor),
      .file_id = st.stx_ino,
      .link_count = dir ? 1u : st.stx_nlink,
      .allocated = blocks_to_bytes(st.stx_blocks),
      .logical = dir ? 0 : st.stx_size,
      .created = (st.stx_mask & STATX_BTIME) != 0 ? to_unix_time(st.stx_btime.tv_sec) : kNoTime,
      .modified = to_unix_time(st.stx_mtime.tv_sec),
      .mount_point = mount_root.value_or(false),
      .mount_known = mount_root.has_value(),
      .mount_id = (st.stx_mask & STATX_MNT_ID) != 0 ? st.stx_mnt_id : 0,
  };
}

}  // namespace

std::string_view system_name() { return "Linux"; }

// Also reject system filesystems mounted elsewhere, e.g. a second procfs under a chroot.
bool Dir::scannable_mount() const {
  struct statfs fs{};
  if (::fstatfs(fd_.get(), &fs) != 0) return false;
  switch (static_cast<unsigned long>(fs.f_type)) {
    case PROC_SUPER_MAGIC:
    case SYSFS_MAGIC:
    case DEVPTS_SUPER_MAGIC:
    case CGROUP_SUPER_MAGIC:
    case CGROUP2_SUPER_MAGIC:
    case DEBUGFS_MAGIC:
    case TRACEFS_MAGIC:
    case SECURITYFS_MAGIC:
    case BPF_FS_MAGIC:
    case AUTOFS_SUPER_MAGIC:
    case NSFS_MAGIC:
      return false;
    default:
      return true;
  }
}

std::expected<void, std::error_code> clone_at(int, const std::string&, int, const std::string&) {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

std::expected<DirInfo, std::error_code> Dir::info() const {
  struct statx st{};
  return retry_eintr([&] {
           return ::statx(fd_.get(), "", AT_EMPTY_PATH | AT_STATX_DONT_SYNC, kStatxMask, &st);
         })
      .transform([&](int) {
        const Entry entry = entry_of(st);
        return DirInfo{.dev = entry.dev,
                       .file_id = entry.file_id,
                       .allocated = entry.allocated,
                       .created = entry.created,
                       .modified = entry.modified,
                       .mount_point = entry.mount_point,
                       .mount_known = entry.mount_known,
                       .mount_id = entry.mount_id};
      });
}

// getdents64 fills the buffer with records that start on 8-byte boundaries; the name in each is
// NUL-terminated.
std::expected<void, std::error_code> Dir::read_entries(EntryBuffer& buffer,
                                                       EntryCallback callback) const {
  const std::span<std::byte> bytes = buffer.bytes();
  while (true) {
    const auto count =
        retry_eintr([&] { return ::getdents64(fd_.get(), bytes.data(), bytes.size()); });
    if (!count) return std::unexpected(count.error());
    if (*count == 0) return {};
    const auto end = static_cast<std::size_t>(*count);
    std::size_t pos = 0;
    while (pos < end) {
      const auto* record = reinterpret_cast<const dirent64*>(bytes.data() + pos);
      if (record->d_reclen == 0 || record->d_reclen > end - pos) {
        return std::unexpected(errno_code(EIO));
      }
      pos += record->d_reclen;
      const std::string_view name(record->d_name);
      if (name == "." || name == "..") continue;
      auto entry = lstat_at(name);
      if (!entry) {
        callback(std::unexpected(EntryError{.name = name, .error = entry.error()}));
        continue;
      }
      entry->name = name;
      callback(*entry);
    }
  }
}

// name.data() works as a C string: in the entry buffer and in a std::string a NUL follows it.
std::expected<Entry, std::error_code> Dir::lstat_at(std::string_view name) const {
  if (name.find('\0') != std::string_view::npos) return std::unexpected(errno_code(EINVAL));
  struct statx st{};
  const auto result =
      retry_eintr([&] { return ::statx(fd_.get(), name.data(), kStatxFlags, kStatxMask, &st); });
  if (!result) return std::unexpected(result.error());
  return entry_of(st);
}

std::expected<Entry, std::error_code> Dir::stat_at(const std::string& name) const {
  return lstat_at(name);
}

// The immutable and append-only attributes need an open file (FS_IOC_GETFLAGS); delete is off on
// Linux.
Lock Dir::lock_at(const std::string&) const { return Lock::none; }

Clocks read_clocks() {
  const auto read = [](clockid_t clock) {
    timespec t{};
    ::clock_gettime(clock, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1'000'000'000 +
           static_cast<std::uint64_t>(t.tv_nsec);
  };
  return Clocks{.awake_ns = read(CLOCK_MONOTONIC), .total_ns = read(CLOCK_BOOTTIME)};
}

std::optional<std::size_t> performance_cores() { return std::nullopt; }

void stop_dataless_downloads_of_thread() {}

void run_thread_at_full_speed() {}

std::optional<std::string> sysctl_text(const char*) { return std::nullopt; }

std::optional<std::uint64_t> sysctl_number(const char*) { return std::nullopt; }

std::expected<VolumeSpace, std::error_code> volume_space(const char* path) {
  struct statvfs info{};
  const auto result = retry_eintr([&] { return ::statvfs(path, &info); });
  if (!result) return std::unexpected(result.error());
  const std::uint64_t block = info.f_frsize;
  return VolumeSpace{.total = info.f_blocks * block, .available = info.f_bavail * block};
}

// The mount point is the highest folder above the path on the same device.
std::expected<VolumeNodes, std::error_code> volume_nodes(const char* path) {
  struct statvfs info{};
  const auto result = retry_eintr([&] { return ::statvfs(path, &info); });
  if (!result) return std::unexpected(result.error());
  std::error_code error;
  std::filesystem::path current = std::filesystem::canonical(path, error);
  if (error) return std::unexpected(error);
  struct stat st{};
  if (::stat(current.c_str(), &st) != 0) return std::unexpected(last_error());
  const dev_t device = st.st_dev;
  while (current.has_relative_path()) {
    const std::filesystem::path parent = current.parent_path();
    if (::stat(parent.c_str(), &st) != 0 || st.st_dev != device) break;
    current = parent;
  }
  return VolumeNodes{.mount_point = current.native(),
                     .used = info.f_files >= info.f_ffree ? info.f_files - info.f_ffree : 0};
}

namespace {

// The handler can only write to a pipe; a signalfd would need the signals blocked in every
// thread, and the HTTP threads start before the watch.
std::array<int, 2> signal_pipe{-1, -1};

extern "C" void on_stop_signal(int signal) {
  const int saved = errno;
  const auto byte = static_cast<unsigned char>(signal);
  [[maybe_unused]] const auto written = ::write(signal_pipe[1], &byte, 1);
  errno = saved;
}

void default_stop_signals() {
  ::signal(SIGINT, SIG_DFL);
  ::signal(SIGTERM, SIG_DFL);
}

constexpr std::uint64_t kSignalEvent = 0;

}  // namespace

StopWatch::StopWatch(std::span<const int> pids)
    : queue_(::epoll_create1(EPOLL_CLOEXEC)), early_(std::nullopt) {
  if (queue_.get() < 0) {
    early_ = std::unexpected(last_error());
    return;
  }
  if (signal_pipe[0] < 0 && ::pipe2(signal_pipe.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
    early_ = std::unexpected(last_error());
    return;
  }
  std::array<unsigned char, 64> old{};
  while (::read(signal_pipe[0], old.data(), old.size()) > 0) {
  }
  const auto add = [&](int fd, std::uint64_t data) {
    epoll_event event{.events = EPOLLIN, .data = {.u64 = data}};
    return ::epoll_ctl(queue_.get(), EPOLL_CTL_ADD, fd, &event);
  };
  if (add(signal_pipe[0], kSignalEvent) != 0) {
    early_ = std::unexpected(last_error());
    return;
  }
  for (const int pid : pids) {
    const auto fd = static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
    if (fd < 0) {
      if (errno != ESRCH) {
        early_ = std::unexpected(last_error());
        return;
      }
      early_ = StopEvent{.exited_pid = pid};
      return;
    }
    processes_.emplace_back(fd);
    if (add(fd, static_cast<std::uint64_t>(pid)) != 0) {
      early_ = std::unexpected(last_error());
      return;
    }
  }
  struct sigaction action{};
  action.sa_handler = on_stop_signal;
  action.sa_flags = SA_RESTART;
  sigemptyset(&action.sa_mask);
  ::sigaction(SIGINT, &action, nullptr);
  ::sigaction(SIGTERM, &action, nullptr);
}

StopWatch::~StopWatch() { default_stop_signals(); }

std::expected<StopEvent, std::error_code> StopWatch::wait() {
  if (!early_) return std::unexpected(early_.error());
  if (*early_) return **early_;
  epoll_event event{};
  const auto woke = retry_eintr([&] { return ::epoll_wait(queue_.get(), &event, 1, -1); });
  default_stop_signals();
  if (!woke) return std::unexpected(woke.error());
  if (event.data.u64 != kSignalEvent) {
    return StopEvent{.exited_pid = static_cast<int>(event.data.u64)};
  }
  unsigned char signal = 0;
  if (::read(signal_pipe[0], &signal, 1) != 1) return std::unexpected(last_error());
  return StopEvent{.signal = signal};
}

std::expected<std::filesystem::path, std::error_code> executable_path() {
  std::error_code error;
  auto path = std::filesystem::canonical("/proc/self/exe", error);
  if (error) return std::unexpected(error);
  return path;
}

AlertAnswer show_alert(const Alert&, std::stop_token) { return AlertAnswer::cancel; }

bool reveal_path(const std::string&) { return false; }

bool open_url(const std::string& url, std::stop_token stop) {
  if (stop.stop_requested() || desktop_binary().empty()) return false;
  const std::array<std::string, 2> argv{"xdg-open", url};
  const auto child = spawn(argv, Output::discard, Output::discard);
  if (!child) return false;
  if (stop.stop_possible()) {
    // Keep the pid reserved until the callback has finished. Only stop our launcher,
    // never the browser processes that it may have started.
    const std::stop_callback cancel(stop, [pid = child->pid] {
      (void)terminate(pid);
      if (!child_exited(pid, std::chrono::milliseconds(200))) (void)kill_process(pid);
    });
    siginfo_t info{};
    (void)retry_eintr(
        [&] { return ::waitid(P_PID, static_cast<id_t>(child->pid), &info, WEXITED | WNOWAIT); });
  }
  const auto status = wait_child(child->pid);
  return status && status->code == 0;
}

}  // namespace maior::os
