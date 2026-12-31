// clang-format off
#include "scan/windows_util.h"
// clang-format on

#include <objbase.h>
#include <psapi.h>
#include <shellapi.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <format>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "scan/os.h"
#include "scan/windows_desktop_process.h"

namespace maior::os {
namespace {

using win::errno_code;
using win::handle_of;
using win::last_win_error;
using win::win_error;

// The exit code that terminate() gives a process that does not watch for a stop: the code of a
// console program that Ctrl-C ended. wait_child reports such a code as "killed", as a signal.
constexpr UINT kKilledCode = 0xC000013A;

std::optional<int> exit_code_of(DWORD code) {
  // NTSTATUS error codes: a crash, or TerminateProcess with kKilledCode.
  if ((code & 0xC0000000) == 0xC0000000) return std::nullopt;
  return static_cast<int>(code);
}

std::uint64_t micros_of(const FILETIME& time) {
  return ((std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime) / 10;
}

// The process handles of spawned children by pid, until wait_child takes them: the pid alone
// could name another process once the child has gone.
class Children {
 public:
  void add(int pid, HANDLE process) {
    std::lock_guard lock(mutex_);
    handles_[pid] = process;
  }

  [[nodiscard]] HANDLE take(int pid) {
    std::lock_guard lock(mutex_);
    const auto found = handles_.find(pid);
    if (found == handles_.end()) return nullptr;
    const HANDLE process = found->second;
    handles_.erase(found);
    return process;
  }

 private:
  std::mutex mutex_;
  std::unordered_map<int, HANDLE> handles_;
};

Children& children() {
  static Children all;
  return all;
}

// One argument as CommandLineToArgvW and the C runtime read it back.
void append_quoted(std::wstring& line, std::wstring_view arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring_view::npos) {
    line += arg;
    return;
  }
  line += L'"';
  std::size_t backslashes = 0;
  for (const wchar_t c : arg) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    line.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
    backslashes = 0;
    line += c;
  }
  line.append(backslashes * 2, L'\\');
  line += L'"';
}

std::wstring command_line(std::span<const std::string> argv) {
  std::wstring line;
  for (const std::string& arg : argv) {
    if (!line.empty()) line += L' ';
    append_quoted(line, win::to_wide(arg));
  }
  return line;
}

// The program as posix_spawnp finds it: a name with a folder as it is, a bare name only in the
// folders of PATH (".exe" added when it has no extension). CreateProcessW alone would try the
// folder of maior and the current folder first.
std::expected<std::wstring, std::error_code> program_path(const std::string& program) {
  const std::wstring name = win::to_wide(program);
  if (name.find_first_of(L"/\\:") != std::wstring::npos) return name;
  std::wstring folders(::GetEnvironmentVariableW(L"PATH", nullptr, 0), L'\0');
  if (folders.empty()) return std::unexpected(errno_code(ENOENT));
  folders.resize(
      ::GetEnvironmentVariableW(L"PATH", folders.data(), static_cast<DWORD>(folders.size())));
  std::wstring found(32768, L'\0');
  const DWORD size = ::SearchPathW(folders.c_str(), name.c_str(), L".exe",
                                   static_cast<DWORD>(found.size()), found.data(), nullptr);
  if (size == 0 || size >= found.size()) return std::unexpected(errno_code(ENOENT));
  found.resize(size);
  return found;
}

// A handle that the child inherits; closed here after CreateProcess.
std::expected<Fd, std::error_code> inheritable_copy(HANDLE handle) {
  HANDLE copy = nullptr;
  if (!::DuplicateHandle(::GetCurrentProcess(), handle, ::GetCurrentProcess(), &copy, 0, TRUE,
                         DUPLICATE_SAME_ACCESS)) {
    return std::unexpected(last_win_error());
  }
  return win::own(copy);
}

std::expected<Fd, std::error_code> null_device() {
  SECURITY_ATTRIBUTES inherit{.nLength = sizeof(SECURITY_ATTRIBUTES), .bInheritHandle = TRUE};
  Fd handle = win::own(::CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0,
                                     nullptr));
  if (handle.get() == -1) return std::unexpected(last_win_error());
  return handle;
}

// Read end and write end; neither is inheritable yet.
std::expected<std::pair<Fd, Fd>, std::error_code> make_pipe(DWORD size = 0) {
  HANDLE read_end = nullptr;
  HANDLE write_end = nullptr;
  if (!::CreatePipe(&read_end, &write_end, nullptr, size)) return std::unexpected(last_win_error());
  return std::pair(win::own(read_end), win::own(write_end));
}

std::expected<Fd, std::error_code> child_end(const Fd& end) {
  return inheritable_copy(handle_of(end));
}

std::expected<Fd, std::error_code> standard_handle(DWORD which) {
  const HANDLE handle = ::GetStdHandle(which);
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return null_device();
  auto copy = inheritable_copy(handle);
  if (!copy) return null_device();
  return copy;
}

// The child inherits only its three standard handles.
std::expected<Child, std::error_code> spawn_process(std::span<const std::string> argv, Output out,
                                                    Output err, Input in, wchar_t* environment,
                                                    Fd* retained, SshProcess* ssh = nullptr) {
  if (argv.empty()) return std::unexpected(errno_code(EINVAL));
  const auto program = program_path(argv.front());
  if (!program) return std::unexpected(program.error());
  std::pair<Fd, Fd> output;
  if (out == Output::capture || err == Output::capture) {
    auto made = make_pipe(ssh ? 64 * 1024 : 0);
    if (!made) return std::unexpected(made.error());
    output = std::move(*made);
  }
  std::pair<Fd, Fd> input;
  if (in == Input::pipe) {
    auto made = make_pipe();
    if (!made) return std::unexpected(made.error());
    input = std::move(*made);
  }
  auto stdin_handle = in == Input::pipe ? child_end(input.first) : null_device();
  if (!stdin_handle) return std::unexpected(stdin_handle.error());
  const auto handle_for = [&](Output mode, DWORD which) -> std::expected<Fd, std::error_code> {
    switch (mode) {
      case Output::discard:
        return null_device();
      case Output::inherit:
        return standard_handle(which);
      case Output::capture:
        return child_end(output.second);
    }
    return null_device();
  };
  auto stdout_handle = handle_for(out, STD_OUTPUT_HANDLE);
  if (!stdout_handle) return std::unexpected(stdout_handle.error());
  std::pair<Fd, Fd> diagnostics;
  if (ssh) {
    auto made = make_pipe();
    if (!made) return std::unexpected(made.error());
    diagnostics = std::move(*made);
  }
  auto stderr_handle = ssh ? child_end(diagnostics.second) : handle_for(err, STD_ERROR_HANDLE);
  if (!stderr_handle) return std::unexpected(stderr_handle.error());

  std::array<HANDLE, 3> inherited{handle_of(*stdin_handle), handle_of(*stdout_handle),
                                  handle_of(*stderr_handle)};
  SIZE_T size = 0;
  ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  std::vector<std::byte> list_memory(size);
  auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list_memory.data());
  if (!::InitializeProcThreadAttributeList(list, 1, 0, &size)) {
    return std::unexpected(last_win_error());
  }
  const bool updated =
      ::UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                  sizeof(HANDLE) * inherited.size(), nullptr, nullptr);
  if (!updated) {
    const auto error = last_win_error();
    ::DeleteProcThreadAttributeList(list);
    return std::unexpected(error);
  }
  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = inherited[0];
  startup.StartupInfo.hStdOutput = inherited[1];
  startup.StartupInfo.hStdError = inherited[2];
  startup.lpAttributeList = list;
  std::wstring line = command_line(argv);
  PROCESS_INFORMATION process{};
  DWORD launch_flags =
      in == Input::detached || retained ? CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP : 0;
  if (ssh) launch_flags |= CREATE_SUSPENDED;
  const bool created =
      ::CreateProcessW(program->c_str(), line.data(), nullptr, nullptr, TRUE,
                       EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | launch_flags,
                       environment, nullptr, &startup.StartupInfo, &process);
  const auto error = created ? std::error_code() : last_win_error();
  ::DeleteProcThreadAttributeList(list);
  if (!created) return std::unexpected(error);
  const Fd thread = win::own(process.hThread);
  if (ssh) {
    // No instruction, including spawning a proxy, runs outside this job.
    if (!::AssignProcessToJobObject(handle_of(ssh->job), process.hProcess) ||
        ::ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
      const auto failure = last_win_error();
      ::TerminateProcess(process.hProcess, kKilledCode);
      ::CloseHandle(process.hProcess);
      return std::unexpected(failure);
    }
    ssh->diagnostics = std::move(diagnostics.first);
  }
  const int pid = static_cast<int>(process.dwProcessId);
  if (retained)
    *retained = win::own(process.hProcess);
  else
    children().add(pid, process.hProcess);
  return Child{.pid = pid, .output = std::move(output.first), .input = std::move(input.second)};
}

}  // namespace

std::expected<Child, std::error_code> spawn(std::span<const std::string> argv, Output out,
                                            Output err, Input in) {
  return spawn_process(argv, out, err, in, nullptr, nullptr);
}

std::expected<Child, std::error_code> win::start_window_helper(std::span<const std::string> argv,
                                                               wchar_t* environment, Fd& process) {
  return spawn_process(argv, Output::capture, Output::discard, Input::pipe, environment, &process);
}

std::string windows_ssh_program() {
  std::wstring system(32768, L'\0');
  const auto size = ::GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
  if (size == 0 || size >= system.size()) return {};
  system.resize(size);
  return win::to_utf8(system + L"\\OpenSSH\\ssh.exe");
}

std::expected<SshProcess, std::error_code> start_ssh_process(std::span<const std::string> argv) {
  if (argv.empty() || !std::filesystem::path(win::to_wide(argv.front())).is_absolute())
    return std::unexpected(errno_code(EINVAL));
  SshProcess ssh;
  ssh.job = win::own(::CreateJobObjectW(nullptr, nullptr));
  if (ssh.job.get() == 0) return std::unexpected(last_win_error());
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!::SetInformationJobObject(handle_of(ssh.job), JobObjectExtendedLimitInformation, &limits,
                                 sizeof(limits))) {
    return std::unexpected(last_win_error());
  }
  auto child = spawn_process(argv, Output::capture, Output::capture, Input::pipe, nullptr,
                             &ssh.process, &ssh);
  if (!child) return std::unexpected(child.error());
  ssh.input = std::move(child->input);
  ssh.output = std::move(child->output);
  return ssh;
}

std::optional<int> ssh_exit(const Fd& process, std::chrono::milliseconds timeout) {
  if (::WaitForSingleObject(handle_of(process), static_cast<DWORD>(timeout.count())) ==
      WAIT_TIMEOUT)
    return std::nullopt;
  DWORD code = 0;
  if (!::GetExitCodeProcess(handle_of(process), &code)) return -1;
  return exit_code_of(code).value_or(-1);
}

bool ssh_stream_handles() {
  return ::GetFileType(::GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE &&
         ::GetFileType(::GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_PIPE;
}

std::expected<ExitStatus, std::error_code> wait_child(int pid) {
  HANDLE process = children().take(pid);
  if (process == nullptr) {
    process = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE,
                            static_cast<DWORD>(pid));
    if (process == nullptr) return std::unexpected(errno_code(ECHILD));
  }
  const Fd owned = win::own(process);
  if (::WaitForSingleObject(process, INFINITE) != WAIT_OBJECT_0) {
    return std::unexpected(last_win_error());
  }
  DWORD code = 0;
  if (!::GetExitCodeProcess(process, &code)) return std::unexpected(last_win_error());
  FILETIME created{};
  FILETIME exited{};
  FILETIME kernel{};
  FILETIME user{};
  ::GetProcessTimes(process, &created, &exited, &kernel, &user);
  PROCESS_MEMORY_COUNTERS memory{};
  ::K32GetProcessMemoryInfo(process, &memory, sizeof(memory));
  return ExitStatus{.code = exit_code_of(code),
                    .max_rss = memory.PeakWorkingSetSize,
                    .user_us = micros_of(user),
                    .system_us = micros_of(kernel)};
}

std::expected<std::size_t, std::error_code> read_some(const Fd& fd, std::span<char> buffer) {
  DWORD count = 0;
  const auto size = static_cast<DWORD>(std::min<std::size_t>(buffer.size(), 1u << 30));
  if (!::ReadFile(handle_of(fd), buffer.data(), size, &count, nullptr)) {
    const DWORD error = ::GetLastError();
    // The writer closed its end.
    if (error == ERROR_BROKEN_PIPE || error == ERROR_HANDLE_EOF) return 0;
    return std::unexpected(win_error(error));
  }
  return count;
}

// A read of an anonymous pipe cannot wait for a second handle, so this looks every 20 ms.
std::expected<std::size_t, std::error_code> read_some(const Fd& fd, std::span<char> buffer,
                                                      std::stop_token stop) {
  while (!stop.stop_requested()) {
    DWORD available = 0;
    if (!::PeekNamedPipe(handle_of(fd), nullptr, 0, nullptr, &available, nullptr)) {
      const DWORD error = ::GetLastError();
      if (error == ERROR_BROKEN_PIPE || error == ERROR_HANDLE_EOF) return 0;
      return std::unexpected(win_error(error));
    }
    if (available > 0) {
      return read_some(fd, buffer.first(std::min<std::size_t>(buffer.size(), available)));
    }
    ::Sleep(20);
  }
  return 0;
}

std::expected<std::string, std::error_code> read_all(const Fd& fd) {
  std::string text;
  std::array<char, 16 * 1024> chunk{};
  while (true) {
    const auto count = read_some(fd, chunk);
    if (!count) return std::unexpected(count.error());
    if (*count == 0) return text;
    text.append(chunk.data(), *count);
  }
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
  const Fd process = win::own(::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                            static_cast<DWORD>(pid)));
  if (process.get() == 0 || process.get() == -1) return ::GetLastError() == ERROR_ACCESS_DENIED;
  return ::WaitForSingleObject(handle_of(process), 0) == WAIT_TIMEOUT;
}

bool child_exited(int pid, std::chrono::milliseconds timeout) {
  // spawn keeps the original process handle until wait_child, even after the process ends.
  const Fd process = win::own(::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
  if (process.get() == 0 || process.get() == -1) return ::GetLastError() == ERROR_INVALID_PARAMETER;
  return ::WaitForSingleObject(handle_of(process), static_cast<DWORD>(timeout.count())) ==
         WAIT_OBJECT_0;
}

namespace {

// Windows has no SIGTERM. A process that watches for a stop (StopWatch) has an event of this name;
// terminate() sets it, and the process stops as on SIGTERM. A process without one is ended, as
// SIGTERM ends a process that does not catch it.
std::wstring stop_event_name(int pid) { return std::format(L"Local\\maior-stop-{}", pid); }

std::mutex watch_mutex;
HANDLE watched_event = nullptr;  // the event of the StopWatch that waits, or null
std::atomic<int> stop_signal{SIGTERM};

BOOL WINAPI on_console_event(DWORD type) {
  std::lock_guard lock(watch_mutex);
  if (watched_event == nullptr) return FALSE;
  stop_signal = type == CTRL_C_EVENT ? SIGINT : SIGTERM;
  ::SetEvent(watched_event);
  return TRUE;
}

void stop_watching() {
  std::lock_guard lock(watch_mutex);
  if (watched_event == nullptr) return;
  watched_event = nullptr;
  ::SetConsoleCtrlHandler(on_console_event, FALSE);
}

}  // namespace

std::expected<void, std::error_code> terminate(int pid) {
  if (pid <= 0) return std::unexpected(errno_code(EINVAL));
  const Fd event = win::own(::OpenEventW(EVENT_MODIFY_STATE, FALSE, stop_event_name(pid).c_str()));
  if (event.get() != 0 && event.get() != -1) {
    if (!::SetEvent(handle_of(event))) return std::unexpected(last_win_error());
    return {};
  }
  const Fd process = win::own(::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid)));
  if (process.get() == 0 || process.get() == -1) return std::unexpected(last_win_error());
  if (!::TerminateProcess(handle_of(process), kKilledCode)) {
    return std::unexpected(last_win_error());
  }
  return {};
}

std::expected<void, std::error_code> kill_process(int pid) {
  if (pid <= 0) return std::unexpected(errno_code(EINVAL));
  const Fd process = win::own(::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid)));
  if (process.get() == 0 || process.get() == -1) return std::unexpected(last_win_error());
  if (!::TerminateProcess(handle_of(process), kKilledCode)) {
    return std::unexpected(last_win_error());
  }
  return {};
}

// Ctrl-C and Ctrl-Break of the console and terminate() of another process count from here on.
StopWatch::StopWatch(std::span<const int> pids) : early_(std::nullopt) {
  queue_ = win::own(::CreateEventW(nullptr, TRUE, FALSE, stop_event_name(process_id()).c_str()));
  if (queue_.get() == 0 || queue_.get() == -1) {
    early_ = std::unexpected(last_win_error());
    return;
  }
  for (const int pid : pids) {
    Fd process = win::own(::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    if (process.get() == 0 || process.get() == -1) {
      if (::GetLastError() != ERROR_INVALID_PARAMETER) {
        early_ = std::unexpected(last_win_error());
        return;
      }
      early_ = StopEvent{.exited_pid = pid};
      return;
    }
    processes_.push_back(std::move(process));
    pids_.push_back(pid);
  }
  std::lock_guard lock(watch_mutex);
  watched_event = handle_of(queue_);
  stop_signal = SIGTERM;
  // A child of a new process group starts with Ctrl-C turned off.
  ::SetConsoleCtrlHandler(nullptr, FALSE);
  ::SetConsoleCtrlHandler(on_console_event, TRUE);
}

StopWatch::~StopWatch() { stop_watching(); }

std::expected<StopEvent, std::error_code> StopWatch::wait() {
  if (!early_) return std::unexpected(early_.error());
  if (*early_) return **early_;
  std::vector<HANDLE> handles{handle_of(queue_)};
  for (const Fd& process : processes_) handles.push_back(handle_of(process));
  if (handles.size() > MAXIMUM_WAIT_OBJECTS) return std::unexpected(errno_code(EINVAL));
  const DWORD woke =
      ::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
  stop_watching();
  // From here a second terminate() ends the process.
  queue_ = Fd();
  if (woke == WAIT_FAILED) return std::unexpected(last_win_error());
  const DWORD index = woke - WAIT_OBJECT_0;
  if (index == 0) return StopEvent{.signal = stop_signal.load()};
  if (index < handles.size()) return StopEvent{.exited_pid = pids_[index - 1]};
  return std::unexpected(errno_code(EIO));
}

std::expected<StopEvent, std::error_code> wait_for_stop(std::span<const int> pids) {
  StopWatch watch(pids);
  return watch.wait();
}

void stop_at_input_end(std::function<void(std::string_view)> on_input) {
  std::thread([on_input = std::move(on_input)] {
    const HANDLE input = ::GetStdHandle(STD_INPUT_HANDLE);
    std::array<char, 4096> chunk{};
    DWORD count = 0;
    while (input != nullptr && input != INVALID_HANDLE_VALUE &&
           ::ReadFile(input, chunk.data(), static_cast<DWORD>(chunk.size()), &count, nullptr) &&
           count > 0) {
      if (on_input) on_input(std::string_view(chunk.data(), count));
    }
    if (on_input) on_input({});
    (void)terminate(process_id());
  }).detach();
}

void ignore_broken_pipe() {}

std::expected<std::uint16_t, std::error_code> free_local_port() {
  static const int started = [] {
    WSADATA data{};
    return ::WSAStartup(MAKEWORD(2, 2), &data);
  }();
  if (started != 0) return std::unexpected(win_error(static_cast<DWORD>(started)));
  const SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (socket == INVALID_SOCKET) return std::unexpected(win_error(::WSAGetLastError()));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  int size = sizeof(address);
  std::error_code error;
  if (::bind(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
      ::getsockname(socket, reinterpret_cast<sockaddr*>(&address), &size) != 0) {
    error = win_error(::WSAGetLastError());
  }
  ::closesocket(socket);
  if (error) return std::unexpected(error);
  return ntohs(address.sin_port);
}

// Explorer opens the folder with the item selected. It ends with code 1 even when it works, so
// only the start counts.
bool reveal_path(const std::string& path) {
  std::wstring target = win::to_wide(path);
  std::ranges::replace(target, L'/', L'\\');
  // The full path: a bare name would be looked up in the current folder first.
  std::array<wchar_t, MAX_PATH> windows{};
  const UINT size = ::GetWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
  if (size == 0 || size >= windows.size()) return false;
  const std::wstring explorer = std::wstring(windows.data(), size) + L"\\explorer.exe";
  std::wstring line = L"explorer.exe /select,";
  append_quoted(line, target);
  STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW)};
  PROCESS_INFORMATION process{};
  if (!::CreateProcessW(explorer.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
    return false;
  }
  ::CloseHandle(process.hThread);
  ::CloseHandle(process.hProcess);
  return true;
}

bool open_url(const std::string& url, std::stop_token stop) {
  if (stop.stop_requested()) return false;
  const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  const auto result = reinterpret_cast<INT_PTR>(::ShellExecuteW(
      nullptr, L"open", win::to_wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
  if (SUCCEEDED(com)) ::CoUninitialize();
  return result > 32;
}

}  // namespace maior::os
