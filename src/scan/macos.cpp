#include <fcntl.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <signal.h>
#include <sys/clonefile.h>
#include <sys/event.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <format>

#include "scan/posix.h"
#include "util/saturate.h"

namespace maior::os {
namespace {

std::uint64_t blocks_to_bytes(blkcnt_t blocks) {
  return maior::blocks_to_bytes(static_cast<std::uint64_t>(std::max<blkcnt_t>(blocks, 0)));
}

// Its output goes to /dev/null; true when it ends with 0.
bool run_and_wait(std::vector<std::string> argv) {
  const auto child = spawn(argv, Output::discard, Output::discard);
  if (!child) return false;
  const auto status = wait_child(child->pid);
  return status && status->code == 0;
}

}  // namespace

std::expected<DirInfo, std::error_code> Dir::info() const {
  struct stat st{};
  return retry_eintr([&] { return ::fstat(fd_.get(), &st); }).transform([&](int) {
    return DirInfo{.dev = st.st_dev,
                   .file_id = st.st_ino,
                   .allocated = blocks_to_bytes(st.st_blocks),
                   .created = to_unix_time(st.st_birthtimespec.tv_sec),
                   .modified = to_unix_time(st.st_mtimespec.tv_sec)};
  });
}

std::expected<void, std::error_code> Dir::read_entries(EntryBuffer& buffer,
                                                       EntryCallback callback) const {
  return read_entries(buffer, kFullRequest, callback);
}

std::expected<void, std::error_code> Dir::read_entries(EntryBuffer& buffer,
                                                       const AttrRequest& request,
                                                       EntryCallback callback) const {
  attrlist list{
      .bitmapcount = ATTR_BIT_MAP_COUNT,
      .commonattr = request.common,
      .dirattr = request.dir,
      .fileattr = request.file,
      .forkattr = request.extended,
  };
  const std::span<std::byte> bytes = buffer.bytes();
  bool first = true;
  while (true) {
    const auto count = retry_eintr([&] {
      return ::getattrlistbulk(fd_.get(), &list, bytes.data(), bytes.size(),
                               list.forkattr ? FSOPT_ATTR_CMN_EXTENDED : 0);
    });
    if (!count) {
      // Older file systems can reject the extended bitmap. Retry before
      // consuming any entries so no name can be reported twice.
      if (first && list.forkattr &&
          (count.error().value() == EINVAL || count.error().value() == ENOTSUP)) {
        list.forkattr = 0;
        list.fileattr &= ~ATTR_FILE_DATAALLOCSIZE;
        continue;
      }
      return std::unexpected(count.error());
    }
    first = false;
    if (*count == 0) return {};
    std::size_t pos = 0;
    for (int i = 0; i < *count; ++i) {
      const auto length = read_u32(bytes, pos);
      if (!length || *length == 0 || *length > bytes.size() - pos) {
        return std::unexpected(errno_code(EIO));
      }
      const auto raw = parse_entry(std::span<const std::byte>(bytes).subspan(pos, *length));
      if (!raw) return std::unexpected(errno_code(EIO));
      deliver(*raw, callback);
      pos += *length;
    }
  }
}

void Dir::deliver(const RawEntry& raw, EntryCallback callback) const {
  if (!raw.name) {
    const int error = raw.error ? static_cast<int>(*raw.error) : EIO;
    callback(std::unexpected(EntryError{.error = errno_code(error)}));
    return;
  }
  if (!raw.error) {
    if (const auto entry = complete_entry(raw)) {
      callback(*entry);
      return;
    }
  }
  auto entry = lstat_at(*raw.name);
  if (!entry) {
    callback(std::unexpected(EntryError{.name = *raw.name, .error = entry.error()}));
    return;
  }
  entry->name = *raw.name;
  callback(*entry);
}

// name.data() works as a C string: in the attribute buffer a NUL follows the name.
std::expected<Entry, std::error_code> Dir::lstat_at(std::string_view name) const {
  if (name.find('\0') != std::string_view::npos) return std::unexpected(errno_code(EINVAL));
  struct stat st{};
  const auto result =
      retry_eintr([&] { return ::fstatat(fd_.get(), name.data(), &st, AT_SYMLINK_NOFOLLOW); });
  if (!result) return std::unexpected(result.error());
  const Kind kind = kind_of_mode(st.st_mode);
  const bool dir = kind == Kind::dir;
  // Unlike the bulk read, lstat on a mount point sees the mounted root, so st_dev differs.
  return Entry{
      .kind = kind,
      .dev = st.st_dev,
      .file_id = st.st_ino,
      .link_count = dir ? 1u : st.st_nlink,
      .allocated = blocks_to_bytes(st.st_blocks),
      .logical = dir ? 0 : static_cast<std::uint64_t>(std::max<off_t>(st.st_size, 0)),
      .created = to_unix_time(st.st_birthtimespec.tv_sec),
      .modified = to_unix_time(st.st_mtimespec.tv_sec),
  };
}

std::expected<Entry, std::error_code> Dir::stat_at(const std::string& name) const {
  return lstat_at(name);
}

Lock Dir::lock_at(const std::string& name) const {
  constexpr std::uint32_t kLockFlags = UF_IMMUTABLE | UF_APPEND | SF_IMMUTABLE | SF_APPEND;
  struct stat st{};
  if (name.find('\0') == std::string::npos &&
      retry_eintr([&] { return ::fstatat(fd_.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW); }) &&
      (st.st_flags & kLockFlags) != 0) {
    return Lock::entry;
  }
  if (retry_eintr([&] { return ::fstat(fd_.get(), &st); }) && (st.st_flags & kLockFlags) != 0) {
    return Lock::dir;
  }
  return Lock::none;
}

Clocks read_clocks() {
  return Clocks{
      .awake_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW),
      .total_ns = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW),
  };
}

void stop_dataless_downloads_of_thread() {
  // A read of a dataless file of iCloud Drive or a File Provider would download it and wait.
  ::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD,
                   IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
}

void run_thread_at_full_speed() {
  // The root walk, directory workers and guided preview each have their own VFS policy.
  stop_dataless_downloads_of_thread();
  // A new thread starts at the default class, below user-initiated; a main thread started from a
  // shell is user-interactive, above it, and keeps that.
  if (::qos_class_self() < QOS_CLASS_USER_INITIATED) {
    ::pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
  }
  const int disk = ::getiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_PROCESS);
  if (disk == IOPOL_THROTTLE || disk == IOPOL_UTILITY || disk == IOPOL_STANDARD) {
    ::setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_PROCESS, IOPOL_IMPORTANT);
  }
}

std::optional<std::size_t> performance_cores() {
  int value = 0;
  std::size_t size = sizeof(value);
  if (::sysctlbyname("hw.perflevel0.physicalcpu", &value, &size, nullptr, 0) != 0 || value <= 0) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(value);
}

std::optional<std::string> sysctl_text(const char* name) {
  std::size_t size = 0;
  if (::sysctlbyname(name, nullptr, &size, nullptr, 0) != 0) return std::nullopt;
  std::string text(size, '\0');
  if (::sysctlbyname(name, text.data(), &size, nullptr, 0) != 0) return std::nullopt;
  text.resize(std::strlen(text.c_str()));
  return text;
}

std::optional<std::uint64_t> sysctl_number(const char* name) {
  std::uint64_t value = 0;
  std::size_t size = sizeof(value);
  if (::sysctlbyname(name, &value, &size, nullptr, 0) != 0) return std::nullopt;
  if (size == sizeof(std::uint32_t)) {
    std::uint32_t small = 0;
    std::memcpy(&small, &value, sizeof(small));
    return small;
  }
  return size == sizeof(value) ? std::optional(value) : std::nullopt;
}

std::expected<VolumeSpace, std::error_code> volume_space(const char* path) {
  struct statfs info{};
  const auto result = retry_eintr([&] { return ::statfs(path, &info); });
  if (!result) return std::unexpected(result.error());
  const std::uint64_t block = info.f_bsize;
  return VolumeSpace{.total = info.f_blocks * block, .available = info.f_bavail * block};
}

std::expected<VolumeNodes, std::error_code> volume_nodes(const char* path) {
  struct statfs info{};
  const auto result = retry_eintr([&] { return ::statfs(path, &info); });
  if (!result) return std::unexpected(result.error());
  return VolumeNodes{.mount_point = info.f_mntonname,
                     .used = info.f_files >= info.f_ffree ? info.f_files - info.f_ffree : 0};
}

// kqueue counts a signal even while it is ignored, so ignoring it turns "end the process" into
// an event here. The default comes back when the wait ends, so a second Ctrl-C still works.
StopWatch::StopWatch(std::span<const int> pids) : queue_(::kqueue()), early_(std::nullopt) {
  if (queue_.get() < 0) {
    early_ = std::unexpected(last_error());
    return;
  }
  const auto add = [&](uintptr_t ident, std::int16_t filter, std::uint32_t flags) {
    struct kevent change{};
    EV_SET(&change, ident, filter, EV_ADD | EV_ONESHOT, flags, 0, nullptr);
    return ::kevent(queue_.get(), &change, 1, nullptr, 0, nullptr);
  };
  for (const int signal : {SIGINT, SIGTERM}) {
    if (add(static_cast<uintptr_t>(signal), EVFILT_SIGNAL, 0) != 0) {
      early_ = std::unexpected(last_error());
      return;
    }
  }
  for (const int pid : pids) {
    if (add(static_cast<uintptr_t>(pid), EVFILT_PROC, NOTE_EXIT) != 0) {
      if (errno != ESRCH) {
        early_ = std::unexpected(last_error());
        return;
      }
      early_ = StopEvent{.exited_pid = pid};
      return;
    }
  }
  ::signal(SIGINT, SIG_IGN);
  ::signal(SIGTERM, SIG_IGN);
}

StopWatch::~StopWatch() {
  ::signal(SIGINT, SIG_DFL);
  ::signal(SIGTERM, SIG_DFL);
}

std::expected<StopEvent, std::error_code> StopWatch::wait() {
  if (!early_) return std::unexpected(early_.error());
  if (*early_) return **early_;
  struct kevent event{};
  const auto woke =
      retry_eintr([&] { return ::kevent(queue_.get(), nullptr, 0, &event, 1, nullptr); });
  ::signal(SIGINT, SIG_DFL);
  ::signal(SIGTERM, SIG_DFL);
  if (!woke) return std::unexpected(woke.error());
  const int ident = static_cast<int>(event.ident);
  if (event.filter == EVFILT_SIGNAL) return StopEvent{.signal = ident};
  return StopEvent{.exited_pid = ident};
}

std::string_view system_name() { return "macOS"; }

std::expected<void, std::error_code> clone_at(int from_dir, const std::string& from, int to_dir,
                                              const std::string& to) {
  if (::clonefileat(from_dir, from.c_str(), to_dir, to.c_str(), 0) != 0) {
    return std::unexpected(last_error());
  }
  return {};
}

bool reveal_path(const std::string& path) { return run_and_wait({"/usr/bin/open", "-R", path}); }

bool open_url(const std::string& url, std::stop_token stop) {
  return !stop.stop_requested() && run_and_wait({"/usr/bin/open", url});
}

std::expected<std::filesystem::path, std::error_code> executable_path() {
  std::uint32_t size = 0;
  ::_NSGetExecutablePath(nullptr, &size);
  std::string path(size, '\0');
  if (::_NSGetExecutablePath(path.data(), &size) != 0)
    return std::unexpected(errno_code(ENAMETOOLONG));
  path.resize(std::strlen(path.c_str()));
  std::error_code error;
  auto canonical = std::filesystem::canonical(path, error);
  if (error) return std::unexpected(error);
  return canonical;
}

}  // namespace maior::os
