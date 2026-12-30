#include "support/files.h"

#if defined(_WIN32)
#include <windows.h>
#include <winioctl.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

#include "support/temp_dir.h"

namespace maior::test {
namespace {

// The path of the maior binary of the build: a command that runs it must not reach the real home.
void check_home(const std::string& shell_command, const CommandOptions& options) {
  if (!shell_command.contains(MAIOR_BINARY)) return;
  if (options.home) {
    require_test_home(*options.home);
  } else {
    require_test_home();
  }
}

}  // namespace

std::string read_text(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

void write_text(const std::filesystem::path& path, std::string_view text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out << text;
  if (!out) throw std::runtime_error("cannot write " + path.string());
}

void write_script(const std::filesystem::path& path, std::string_view body) {
  write_text(path, "#!/bin/sh\n" + std::string(body) + "\n");
  std::filesystem::permissions(path, std::filesystem::perms::owner_all |
                                         std::filesystem::perms::group_read |
                                         std::filesystem::perms::group_exec);
}

std::filesystem::path exact_path(const std::filesystem::path& path) {
#if defined(_WIN32)
  // Not absolute(): it would drop a "..." name or a space at the end of a name.
  std::filesystem::path exact = path;
  return LR"(\\?\)" + exact.make_preferred().native();
#else
  return path;
#endif
}

unsigned file_mode(const std::filesystem::path& path) {
  if (!kFileModes) return 0;
  const auto perms = std::filesystem::symlink_status(path).permissions();
  return static_cast<unsigned>(perms & std::filesystem::perms::all);
}

bool has_mode(const std::filesystem::path& path, std::filesystem::perms mode) {
  return !kFileModes || std::filesystem::symlink_status(path).permissions() == mode;
}

void set_file_mode(const std::filesystem::path& path, unsigned mode) {
  if (!kFileModes) return;
  std::filesystem::permissions(path, static_cast<std::filesystem::perms>(mode));
}

void write_file(const std::filesystem::path& path, std::uint64_t size) {
  std::filesystem::create_directories(path.parent_path());
  std::vector<char> data(size);
  for (std::uint64_t i = 0; i < size; ++i) data[i] = static_cast<char>(i % 251 + 1);
  std::ofstream out(path, std::ios::binary);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  if (!out) throw std::runtime_error("cannot write " + path.string());
}

#if defined(_WIN32)

namespace {

class Handle {
 public:
  explicit Handle(HANDLE handle) : handle_(handle) {}
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() {
    if (handle_ != INVALID_HANDLE_VALUE) ::CloseHandle(handle_);
  }
  [[nodiscard]] HANDLE get() const { return handle_; }

 private:
  HANDLE handle_;
};

// The file or folder itself, a link not followed.
Handle open_entry(const std::filesystem::path& path, DWORD access) {
  return Handle(::CreateFileW(
      path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}

}  // namespace

void write_sparse_file(const std::filesystem::path& path, std::uint64_t size) {
  std::filesystem::create_directories(path.parent_path());
  const Handle file(::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
  DWORD returned = 0;
  LARGE_INTEGER last{.QuadPart = static_cast<LONGLONG>(size) - 1};
  DWORD written = 0;
  if (file.get() == INVALID_HANDLE_VALUE ||
      !::DeviceIoControl(file.get(), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned,
                         nullptr) ||
      !::SetFilePointerEx(file.get(), last, nullptr, FILE_BEGIN) ||
      !::WriteFile(file.get(), "x", 1, &written, nullptr)) {
    throw std::runtime_error("cannot write the sparse file " + path.string());
  }
}

// 100 ns ticks since 1601.
void set_modified_time(const std::filesystem::path& path, std::int64_t seconds) {
  const Handle entry = open_entry(path, FILE_WRITE_ATTRIBUTES);
  const auto ticks = static_cast<std::uint64_t>((seconds + 11'644'473'600) * 10'000'000);
  const FILETIME time{.dwLowDateTime = static_cast<DWORD>(ticks),
                      .dwHighDateTime = static_cast<DWORD>(ticks >> 32)};
  if (entry.get() == INVALID_HANDLE_VALUE || !::SetFileTime(entry.get(), nullptr, &time, &time)) {
    throw std::runtime_error("cannot set the time of " + path.string());
  }
}

std::uint64_t allocated_bytes(const std::filesystem::path& path) {
  const Handle entry = open_entry(path, FILE_READ_ATTRIBUTES);
  FILE_STANDARD_INFO info{};
  if (entry.get() == INVALID_HANDLE_VALUE ||
      !::GetFileInformationByHandleEx(entry.get(), FileStandardInfo, &info, sizeof(info))) {
    throw std::runtime_error("cannot read the size of " + path.string());
  }
  return static_cast<std::uint64_t>(info.AllocationSize.QuadPart);
}

// cmd.exe runs the line (std::system).
CommandResult run_command(const std::string& shell_command, const CommandOptions& options) {
  check_home(shell_command, options);
  const TempDir dir;
  const auto out = dir.path() / "out";
  const auto err = dir.path() / "err";
  const std::string home =
      options.home ? "set \"HOME=" + options.home->generic_string() + "\" && " : std::string();
  // cmd /c drops the first and the last quote of a line that starts with one.
  const std::string line =
      "\"" + home + shell_command + " >" + quoted(out) + " 2>" + quoted(err) + "\"";
  const int status = std::system(line.c_str());
  return CommandResult{.exit_code = status, .out = read_text(out), .err = read_text(err)};
}

// cmd.exe and the C runtime: a path in double quotes (a path has no double quote).
std::string quoted(const std::filesystem::path& path) { return "\"" + path.string() + "\""; }

#else

void write_sparse_file(const std::filesystem::path& path, std::uint64_t size) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out.seekp(static_cast<std::streamoff>(size) - 1);
  out.put('x');
  if (!out) throw std::runtime_error("cannot write the sparse file " + path.string());
}

void set_modified_time(const std::filesystem::path& path, std::int64_t seconds) {
  const timespec time{.tv_sec = seconds, .tv_nsec = 0};
  const timespec times[2] = {time, time};
  if (::utimensat(AT_FDCWD, path.c_str(), times, AT_SYMLINK_NOFOLLOW) != 0) {
    throw std::runtime_error("cannot set the time of " + path.string());
  }
}

std::uint64_t allocated_bytes(const std::filesystem::path& path) {
  struct stat st{};
  if (::lstat(path.c_str(), &st) != 0) throw std::runtime_error("cannot lstat " + path.string());
  return static_cast<std::uint64_t>(st.st_blocks) * 512;
}

// fork and exec, not std::system: the command gets a process group of its own, which the time
// limit kills as a whole.
CommandResult run_command(const std::string& shell_command, const CommandOptions& options) {
  check_home(shell_command, options);
  const TempDir dir;
  const auto out = dir.path() / "out";
  const auto err = dir.path() / "err";
  const std::string home =
      options.home ? "HOME=" + quoted(*options.home) + "; export HOME; " : std::string();
  const std::string line = home + "(" + shell_command + ") >" + quoted(out) + " 2>" + quoted(err);
  const pid_t pid = ::fork();
  if (pid < 0) throw std::runtime_error("cannot fork");
  if (pid == 0) {
    ::setpgid(0, 0);
    ::execl("/bin/sh", "sh", "-c", line.c_str(), static_cast<char*>(nullptr));
    ::_exit(127);
  }
  ::setpgid(pid, pid);
  const auto deadline = std::chrono::steady_clock::now() + options.timeout;
  int status = 0;
  bool timed_out = false;
  while (::waitpid(pid, &status, WNOHANG) == 0) {
    if (std::chrono::steady_clock::now() >= deadline) {
      timed_out = true;
      ::kill(-pid, SIGKILL);
      ::waitpid(pid, &status, 0);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return CommandResult{
      .exit_code = !timed_out && WIFEXITED(status) ? WEXITSTATUS(status) : -1,
      .out = read_text(out),
      .err = read_text(err),
      .timed_out = timed_out,
  };
}

std::string quoted(const std::filesystem::path& path) {
  std::string text = "'";
  for (const char c : path.native()) {
    if (c == '\'') {
      text += "'\\''";
    } else {
      text += c;
    }
  }
  return text + "'";
}

#endif

}  // namespace maior::test
