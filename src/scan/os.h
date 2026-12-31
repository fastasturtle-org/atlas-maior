#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory_resource>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "scan/entry.h"
#include "util/fd.h"
#include "util/file_identity.h"
#include "util/function_ref.h"

#if defined(__APPLE__)
#include "scan/attr_buffer.h"
#endif

namespace maior::os {

// What the system offers beyond the scan.
struct Features {
  bool reveal = false;          // show a path in the file manager
  bool confirm_dialog = false;  // a native dialog that the human at the screen answers
  // maior serve --confirm-remote: delete asks the maior at the other end of maior ssh
  bool confirm_channel = true;
  bool runner = false;  // the signed runner app
  // Permission bits that keep other users out. Windows has none: there a file under the home
  // folder is taken as private.
  bool file_modes = true;
  // A local server can open SSH hosts alongside its own tree.
  bool ssh_sources = true;
  bool ssh_stream = false;  // use the private child pipes instead of a Unix socket
};

#if defined(__APPLE__)
inline constexpr Features kFeatures{.reveal = true, .confirm_dialog = true, .runner = true};
#elif defined(_WIN32)
inline constexpr Features kFeatures{.reveal = true,
                                    .confirm_dialog = true,
                                    .confirm_channel = false,
                                    .file_modes = false,
                                    .ssh_stream = true};
#else
inline constexpr Features kFeatures{};
#endif

// The name of the system for messages: "macOS", "Linux" or "Windows".
[[nodiscard]] std::string_view system_name();

class EntryBuffer {
 public:
  static constexpr std::size_t kDefaultSize = 64 * 1024;

  explicit EntryBuffer(std::size_t size = kDefaultSize);

  [[nodiscard]] std::span<std::byte> bytes();

 private:
  std::vector<std::uint64_t> words_;  // the kernel wants 8-byte alignment
};

struct DirInfo {
  std::int32_t dev = 0;
  std::uint64_t file_id = 0;
  std::uint64_t allocated = 0;
  UnixTime created = kNoTime;
  UnixTime modified = kNoTime;
  bool mount_point = false;
  bool mount_known = true;
  std::uint64_t mount_id = 0;
};

using EntryCallback = FunctionRef<void(const std::expected<Entry, EntryError>&)>;

struct OwnerWrite {
  bool own = false;                  // the directory belongs to the effective user
  std::optional<unsigned> old_mode;  // the bits were added; the permission bits before
};

// A flag that blocks a removal: on the entry, or on its directory.
enum class Lock : std::uint8_t { none, entry, dir };

enum class DriveRefusal : std::uint8_t { unverified, reserved_name, file, other_owner };

class Dir {
 public:
  // Follows symlinks: the root itself may be a link to the tree.
  [[nodiscard]] static std::expected<Dir, std::error_code> open(const std::filesystem::path& path);

  [[nodiscard]] std::expected<Dir, std::error_code> open_at(const char* name) const;

  // Windows OpenSSH config. Open one directory at a time, refusing reparse points along the way.
  [[nodiscard]] static std::expected<Dir, std::error_code> ssh_folder(
      const std::filesystem::path& home, const std::filesystem::path& relative);
  [[nodiscard]] std::expected<std::string, std::error_code> ssh_file(std::string_view name,
                                                                     std::size_t limit) const;
  // At most the first `max` bytes of a regular file of this directory on the file system `dev`:
  // lstat first, so a link, a FIFO, a device or a socket is never opened; then O_NOFOLLOW |
  // O_NONBLOCK and fstat again.
  [[nodiscard]] std::expected<std::string, std::error_code> read_head_at(const char* name,
                                                                         std::size_t max,
                                                                         std::int32_t dev) const;

  [[nodiscard]] std::expected<DirInfo, std::error_code> info() const;
#if defined(__linux__)
  [[nodiscard]] bool scannable_mount() const;
#endif

  // lstat of an entry: a link is not followed. The name of the result is empty.
  [[nodiscard]] std::expected<Entry, std::error_code> stat_at(const std::string& name) const;
  // A Windows data directory, checked without following reparse points. Unknown means protected.
#if defined(_WIN32)
  [[nodiscard]] std::expected<FileIdentity, DriveRefusal> owned_folder_at(
      std::string_view name) const;
#else
  [[nodiscard]] std::expected<FileIdentity, DriveRefusal> owned_folder_at(std::string_view) const {
    return std::unexpected(DriveRefusal::unverified);
  }
#endif
  // unlinkat; with dir, AT_REMOVEDIR. A link is removed, never its target.
  [[nodiscard]] std::expected<void, std::error_code> remove_at(const std::string& name,
                                                               bool dir) const;

  // On the open descriptor (fstat, fchmod), never by path: when the directory belongs to the
  // effective user and lacks the owner's write or search bit, adds both.
  [[nodiscard]] std::expected<OwnerWrite, std::error_code> add_owner_write() const;
  // fchmod on the open descriptor.
  [[nodiscard]] std::expected<void, std::error_code> set_mode(unsigned mode) const;
  // macOS: an immutable or append-only flag of the user or the system. none where the system has
  // no such flags.
  [[nodiscard]] Lock lock_at(const std::string& name) const;

  // One callback per entry ("." and ".." never show up). Fails only for the directory itself;
  // entries delivered before that stay valid.
  [[nodiscard]] std::expected<void, std::error_code> read_entries(EntryBuffer& buffer,
                                                                  EntryCallback callback) const;
  // Names and kinds only, without sizes; stops after `limit` entries or when the callback gives
  // false. A link is listed as a link.
  [[nodiscard]] std::expected<void, std::error_code> read_names(
      std::size_t limit, FunctionRef<bool(std::string_view, Kind)> callback) const;
#if defined(__APPLE__)
  [[nodiscard]] std::expected<void, std::error_code> read_entries(EntryBuffer& buffer,
                                                                  const AttrRequest& request,
                                                                  EntryCallback callback) const;
#endif

 private:
  explicit Dir(Fd fd) : fd_(std::move(fd)) {}

#if defined(__APPLE__)
  void deliver(const RawEntry& raw, EntryCallback callback) const;
#endif
  [[nodiscard]] std::expected<Entry, std::error_code> lstat_at(std::string_view name) const;

  Fd fd_;
#if defined(_WIN32)
  friend class ReviewedDriveFolder;
  // The volume serial number. A listing has no device: every entry is on the volume of its
  // directory, because a mount point is a reparse point and the walk never follows one.
  std::int32_t dev_ = 0;
#endif
};

// stat: follows links, so /tmp gives the identity of /private/tmp.
[[nodiscard]] std::optional<FileIdentity> identity_of(const std::string& path);

// macOS: file reads of the calling thread never download a dataless (cloud) file or folder; they
// fail instead. Elsewhere nothing to do.
void stop_dataless_downloads_of_thread();

// macOS: the calling thread asks for the user-initiated QoS class, and the process for the
// important disk I/O class, when they are lower. A launch job or `taskpolicy` can start the process
// in a low class, slowing down a scan on a busy machine. A QoS clamp of the
// process stays. Elsewhere nothing to do.
void run_thread_at_full_speed();

// The home directory of the user of the process, from the user database, not from $HOME.
[[nodiscard]] std::optional<std::string> home_directory();

struct Clocks {
  std::uint64_t awake_ns = 0;  // stops while the system sleeps
  std::uint64_t total_ns = 0;  // counts the sleep
};

[[nodiscard]] Clocks read_clocks();

// The parts of the time in the local time zone (localtime_r).
[[nodiscard]] std::tm local_time(std::time_t time);

struct Usage {
  std::uint64_t user_us = 0;
  std::uint64_t system_us = 0;
  std::uint64_t max_rss = 0;  // bytes
};

[[nodiscard]] std::expected<Usage, std::error_code> self_usage();

[[nodiscard]] std::optional<std::size_t> performance_cores();
[[nodiscard]] std::optional<std::string> sysctl_text(const char* name);
[[nodiscard]] std::optional<std::uint64_t> sysctl_number(const char* name);

struct VolumeSpace {
  std::uint64_t total = 0;      // bytes
  std::uint64_t available = 0;  // bytes free for this user
};

// The volume that holds the path (statfs).
[[nodiscard]] std::expected<VolumeSpace, std::error_code> volume_space(const char* path);

struct VolumeNodes {
  std::string mount_point;
  std::uint64_t used = 0;  // file nodes in use: files, folders and links of the whole volume
};

[[nodiscard]] std::expected<VolumeNodes, std::error_code> volume_nodes(const char* path);

void raise_open_files_limit();

struct ExitStatus {
  std::optional<int> code;    // nullopt: killed by a signal
  std::uint64_t max_rss = 0;  // bytes
  std::uint64_t user_us = 0;
  std::uint64_t system_us = 0;
};

enum class Output { discard, inherit, capture };
// detached has a null input and starts a separate process group without a new console.
enum class Input { null, pipe, detached };

struct Child {
  int pid = 0;
  Fd output;  // pipe read end, only when capturing
  Fd input;   // pipe write end, only with Input::pipe
};

// argv[0] goes through PATH unless it has a slash. stdin is /dev/null or a pipe, and no other
// fd of ours leaks in. Captured stdout and stderr share one pipe.
[[nodiscard]] std::expected<Child, std::error_code> spawn(std::span<const std::string> argv,
                                                          Output out, Output err,
                                                          Input in = Input::null);

// A Windows SSH job is attached before the child starts. Closing it terminates only this tree.
struct SshProcess {
  Fd process;
  Fd job;
  Fd input;
  Fd output;
  Fd diagnostics;
};
[[nodiscard]] std::string windows_ssh_program();
[[nodiscard]] std::expected<SshProcess, std::error_code> start_ssh_process(
    std::span<const std::string> argv);
[[nodiscard]] std::optional<int> ssh_exit(const Fd& process, std::chrono::milliseconds timeout);
// OpenSSH without a PTY gives the host pipes or socket pairs.
[[nodiscard]] bool ssh_stream_handles();

[[nodiscard]] std::expected<ExitStatus, std::error_code> wait_child(int pid);
// Wait only for our own still-uncollected child. Its pid stays reserved until wait_child.
[[nodiscard]] bool child_exited(int pid, std::chrono::milliseconds timeout);

[[nodiscard]] std::expected<std::string, std::error_code> read_all(const Fd& fd);
// The whole text, in as many writes as it takes.
[[nodiscard]] std::expected<void, std::error_code> write_all(const Fd& fd, std::string_view text);
// 0 at the end of the input.
[[nodiscard]] std::expected<std::size_t, std::error_code> read_some(const Fd& fd,
                                                                    std::span<char> buffer);
// As read_some, but also 0 once `stop` is requested, even when a process still holds the other
// end of the pipe open.
[[nodiscard]] std::expected<std::size_t, std::error_code> read_some(const Fd& fd,
                                                                    std::span<char> buffer,
                                                                    std::stop_token stop);

struct CommandOutput {
  ExitStatus status;
  std::string text;
};

[[nodiscard]] std::expected<CommandOutput, std::error_code> run_command(
    std::span<const std::string> argv, Output err);

[[nodiscard]] bool process_alive(int pid);

// SIGTERM.
[[nodiscard]] std::expected<void, std::error_code> terminate(int pid);
// SIGKILL; on Windows TerminateProcess.
[[nodiscard]] std::expected<void, std::error_code> kill_process(int pid);

struct StopEvent {
  int signal = 0;      // SIGINT or SIGTERM, or 0
  int exited_pid = 0;  // one of the watched processes, or 0
};

// Watches for SIGINT, SIGTERM and the end of the processes (any process of this user, not only a
// child) from construction on. Until wait() returns, the two signals don't end the process, so a
// signal that comes before wait() is not lost. The signal actions are process-wide: they are set
// to SIG_IGN, then back to SIG_DFL by wait() and the destructor, whatever they were before. One
// StopWatch at a time, in a program that sets no other action for these signals.
class StopWatch {
 public:
  explicit StopWatch(std::span<const int> pids);
  StopWatch(const StopWatch&) = delete;
  StopWatch& operator=(const StopWatch&) = delete;
  ~StopWatch();

  // Blocks until the first event.
  [[nodiscard]] std::expected<StopEvent, std::error_code> wait();

 private:
  Fd queue_;  // on Windows the event that the console handler sets
#if !defined(__APPLE__)
  std::vector<Fd> processes_;
#endif
#if defined(_WIN32)
  std::vector<int> pids_;
#endif
  std::expected<std::optional<StopEvent>, std::error_code> early_;
};

[[nodiscard]] std::expected<StopEvent, std::error_code> wait_for_stop(std::span<const int> pids);
// A thread reads standard input to its end, then sends SIGTERM to this process. `on_input` gets
// each piece that was read, then an empty piece at the end of the input, on that thread.
void stop_at_input_end(std::function<void(std::string_view)> on_input = {});

// A write to a pipe whose reader is gone fails with an error instead of ending the process
// (SIGPIPE). Nothing to do on Windows.
void ignore_broken_pipe();

// A port on 127.0.0.1 that was free a moment ago.
[[nodiscard]] std::expected<std::uint16_t, std::error_code> free_local_port();

[[nodiscard]] int process_id();
[[nodiscard]] unsigned user_id();
[[nodiscard]] std::expected<std::filesystem::path, std::error_code> executable_path();

// Local control uses a socket or named pipe owned by this user, never a browser token.
struct LocalPort {
  Fd endpoint;
  Fd second;
  Fd lock;
  std::string path;
};

struct LocalAnswer {
  int pid = 0;
  std::uint64_t started = 0;
  // An error from ask_local means no complete frame was sent. A verified
  // peer with no answer may still finish the request.
  std::optional<std::string> body;
};

[[nodiscard]] bool desktop_pipes();
[[nodiscard]] std::string_view desktop_binary();
[[nodiscard]] std::uint64_t local_start_time();
[[nodiscard]] std::expected<std::vector<std::string>, std::error_code> local_names(
    std::string_view space);
[[nodiscard]] std::expected<LocalPort, std::error_code> bind_local(std::string_view space,
                                                                   std::string_view name,
                                                                   bool concurrent = false);
void listen_local(const Fd& endpoint, std::stop_token stop,
                  FunctionRef<std::string(std::string_view)> respond);
void close_local(LocalPort& port);
[[nodiscard]] std::expected<LocalAnswer, std::error_code> ask_local(
    std::string_view space, std::string_view name, std::string_view request, int expected_pid = 0,
    std::uint64_t expected_start = 0);

// O_EXCL create: file_exists if it's there, and an existing file is never touched.
[[nodiscard]] std::expected<void, std::error_code> write_new_file(const std::filesystem::path& path,
                                                                  std::string_view text,
                                                                  unsigned mode = 0644);

// The text of a file that only this user may read and write. A link is not followed; a file that
// is not regular, belongs to another user, is open to other users or is larger than max_size is
// refused.
[[nodiscard]] std::expected<std::string, std::error_code> read_private_file(
    const std::filesystem::path& path, std::size_t max_size);

// An exclusive lock on a stable sibling of a file that is replaced by rename. Closing the
// descriptor releases it, including on process exit. Never remove the lock file.
[[nodiscard]] std::expected<Fd, std::error_code> lock_private_file(
    const std::filesystem::path& path, bool wait = true);

// The same for a file of this user that others may read but not change: a file the owner wrote
// with an editor.
[[nodiscard]] std::expected<std::string, std::error_code> read_own_file(
    const std::filesystem::path& path, std::size_t max_size);

// Appends the text to a log file of this user (O_APPEND; a new file gets mode 0600). A link is
// not followed and nothing waits on a pipe: a file that is not regular, belongs to another user or
// is open to other users is refused. A file of max_size bytes or more is first renamed to
// <path>.1, over an older one.
[[nodiscard]] std::expected<void, std::error_code> append_private_file(
    const std::filesystem::path& path, std::string_view text, std::uint64_t max_size);

// A copy-on-write copy of a file (clonefileat on macOS); an error where the file system or the
// system has none.
[[nodiscard]] std::expected<void, std::error_code> clone_at(int from_dir, const std::string& from,
                                                            int to_dir, const std::string& to);

// Writes a new file next to the path, then renames it over the path, so a reader sees the old text
// or the new one. A link at the path is replaced, not followed.
[[nodiscard]] std::expected<void, std::error_code> replace_file(const std::filesystem::path& path,
                                                                std::string_view text,
                                                                unsigned mode);

// Large private files go straight to and from the caller's buffers.
struct PrivateInput {
  Fd fd;
  std::uint64_t size;
};
[[nodiscard]] std::optional<PrivateInput> open_private_input(const std::filesystem::path& path);
[[nodiscard]] bool read_exact(const Fd& fd, std::span<std::byte> bytes);
[[nodiscard]] bool replace_private_file(const std::filesystem::path& path,
                                        std::span<const std::string_view> parts);
[[nodiscard]] bool forget_private_file(const std::filesystem::path& path);
// Removes the files of a private directory (mode 0700, of this user) whose names `take` accepts.
// A link is removed, never followed; a directory is left alone. False if the directory is not
// private or cannot be read; a missing directory counts as done.
[[nodiscard]] bool remove_private_files(const std::filesystem::path& dir,
                                        FunctionRef<bool(std::string_view)> take);
// Makes the directory with mode 0700 when it is missing (its parent must exist), then checks it
// on an open descriptor: a directory, not a link, of this user. Mode bits other than 0700 are
// taken away. Not supported on Windows, where SSH uses pipes.
[[nodiscard]] std::expected<void, std::error_code> own_private_dir(
    const std::filesystem::path& dir);

struct Alert {
  std::string title;
  std::string message;
  std::string cancel_button;  // the default button: Return and Escape press it
  std::string confirm_button;
  std::chrono::milliseconds timeout{120'000};
};

enum class AlertAnswer { confirm, cancel };

// Called once by the desktop helper, before it starts the server.
#if defined(_WIN32)
void set_alert_owner_for_desktop();
#else
inline void set_alert_owner_for_desktop() {}
#endif

// A native caution alert shown by this process (CFUserNotification or a Windows task dialog).
// Blocks until a button, the time limit or a stop request. Only the confirm button gives
// confirm; anything else, a failure to show it included, gives cancel.
[[nodiscard]] AlertAnswer show_alert(const Alert& alert, std::stop_token stop);

// Shows the path in the file manager (kFeatures.reveal).
[[nodiscard]] bool reveal_path(const std::string& path);

// Opens the URL in the default browser. A stop interrupts the Linux launcher.
[[nodiscard]] bool open_url(const std::string& url, std::stop_token stop = {});

// Big blocks come straight from anonymous mmap and go back with munmap, so freed memory leaves
// the process at once; the allocator would keep freed large blocks dirty in its cache. Small
// blocks go to new and delete.
[[nodiscard]] std::pmr::memory_resource* page_memory();

}  // namespace maior::os
