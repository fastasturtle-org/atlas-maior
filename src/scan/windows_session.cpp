// clang-format off
#include "scan/windows_util.h"
// clang-format on

#include <sddl.h>

#include <array>
#include <chrono>
#include <format>
#include <thread>

#include "scan/os.h"
#include "scan/session_io.h"
#include "scan/windows_mft.h"
#include "util/siphash.h"

namespace maior::os {
namespace {

using Clock = std::chrono::steady_clock;
using win::handle_of;
using win::last_win_error;
using win::own;

std::wstring owner_of(HANDLE process) {
  HANDLE raw = nullptr;
  if (!::OpenProcessToken(process, TOKEN_QUERY, &raw)) return {};
  Fd token = own(raw);
  DWORD size = 0;
  TOKEN_ELEVATION elevation{};
  if (!::GetTokenInformation(raw, TokenElevation, &elevation, sizeof(elevation), &size) ||
      elevation.TokenIsElevated)
    return {};
  alignas(TOKEN_USER) std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> storage{};
  if (!::GetTokenInformation(raw, TokenUser, storage.data(), static_cast<DWORD>(storage.size()),
                             &size))
    return {};
  auto* user = reinterpret_cast<TOKEN_USER*>(storage.data());
  LPWSTR text = nullptr;
  if (!::ConvertSidToStringSidW(user->User.Sid, &text)) return {};
  std::wstring result(text);
  ::LocalFree(text);
  return result;
}

const std::wstring& owner() {
  static const std::wstring sid = owner_of(::GetCurrentProcess());
  return sid;
}

std::uint64_t started(HANDLE process) {
  FILETIME start{}, exit{}, kernel{}, user{};
  if (!::GetProcessTimes(process, &start, &exit, &kernel, &user)) return 0;
  return (std::uint64_t{start.dwHighDateTime} << 32) | start.dwLowDateTime;
}

std::optional<LocalAnswer> peer(HANDLE pipe, bool client) {
  ULONG pid = 0;
  const BOOL ok = client ? ::GetNamedPipeClientProcessId(pipe, &pid)
                         : ::GetNamedPipeServerProcessId(pipe, &pid);
  if (!ok || pid == 0 || owner().empty()) return std::nullopt;
  const Fd process =
      own(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
  if (::WaitForSingleObject(handle_of(process), 0) != WAIT_TIMEOUT ||
      owner_of(handle_of(process)) != owner())
    return std::nullopt;
  const auto birth = started(handle_of(process));
  if (birth == 0) return std::nullopt;
  return LocalAnswer{.pid = static_cast<int>(pid), .started = birth};
}

std::wstring prefix(std::string_view space) {
  return std::format(L"maior-{:016x}-{}-", siphash24({}, win::to_utf8(owner())),
                     win::to_wide(space));
}

std::wstring address(std::string_view space, std::string_view name) {
  return LR"(\\.\pipe\)" + prefix(space) + win::to_wide(name);
}

class Pipe final : public LocalWire {
 public:
  Pipe(HANDLE pipe, std::stop_token stop) : pipe_(pipe), stop_(std::move(stop)) {}

  bool accept() {
    OVERLAPPED operation{};
    operation.hEvent = handle_of(event_);
    if (::ConnectNamedPipe(pipe_, &operation)) return true;
    const DWORD error = ::GetLastError();
    if (error == ERROR_PIPE_CONNECTED) return true;
    DWORD count = 0;
    return error == ERROR_IO_PENDING && complete(operation, count, Clock::time_point::max());
  }

  bool acknowledge() { return write("!", 1); }
  void wait_for_ack() {
    char end = 0;
    (void)read(&end, 1);
  }

 private:
  bool complete(OVERLAPPED& operation, DWORD& count, Clock::time_point until) {
    while (!stop_.stop_requested() && Clock::now() < until) {
      const auto waited = ::WaitForSingleObject(operation.hEvent, 50);
      if (waited == WAIT_OBJECT_0)
        return ::GetOverlappedResult(pipe_, &operation, &count, FALSE) != 0;
      if (waited != WAIT_TIMEOUT) break;
    }
    ::CancelIoEx(pipe_, &operation);
    // A write can complete just before cancellation. Count those bytes too,
    // so a sent request cannot be reported as a failed send.
    return ::GetOverlappedResult(pipe_, &operation, &count, TRUE) != 0;
  }

  bool transfer(char* buffer, std::size_t size, bool writing) override {
    const auto until = Clock::now() + std::chrono::seconds(5);
    while (size != 0 && !stop_.stop_requested() && Clock::now() < until) {
      DWORD count = 0;
      OVERLAPPED operation{};
      operation.hEvent = handle_of(event_);
      ::ResetEvent(operation.hEvent);
      const auto length = static_cast<DWORD>(size);
      const BOOL done = writing ? ::WriteFile(pipe_, buffer, length, &count, &operation)
                                : ::ReadFile(pipe_, buffer, length, &count, &operation);
      if (!done && (::GetLastError() != ERROR_IO_PENDING || !complete(operation, count, until)))
        return false;
      if (count == 0 || count > size) return false;
      size -= count;
      buffer += count;
    }
    return size == 0;
  }

  HANDLE pipe_;
  std::stop_token stop_;
  Fd event_ = own(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
};

}  // namespace

std::wstring win::ntfs_channel(std::string_view suffix) { return address("ntfs", suffix); }

bool desktop_pipes() {
  return ::GetFileType(::GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE &&
         ::GetFileType(::GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_PIPE;
}

std::string_view desktop_binary() {
  USEROBJECTFLAGS station{};
  DWORD bytes = 0;
  if (!::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_FLAGS, &station,
                                   sizeof(station), &bytes) ||
      !(station.dwFlags & WSF_VISIBLE))
    return {};
  return "AtlasMaior.exe";
}

std::uint64_t local_start_time() { return owner().empty() ? 0 : started(::GetCurrentProcess()); }

std::expected<std::vector<std::string>, std::error_code> local_names(std::string_view space) {
  if (owner().empty()) return std::unexpected(std::make_error_code(std::errc::permission_denied));
  const auto start = prefix(space);
  WIN32_FIND_DATAW entry{};
  const HANDLE list = ::FindFirstFileW(address(space, "*").c_str(), &entry);
  std::vector<std::string> names;
  if (list == INVALID_HANDLE_VALUE) {
    if (::GetLastError() == ERROR_FILE_NOT_FOUND || ::GetLastError() == ERROR_NO_MORE_FILES)
      return names;
    return std::unexpected(last_win_error());
  }
  do {
    const std::wstring_view name(entry.cFileName);
    if (name.starts_with(start)) names.push_back(win::to_utf8(name.substr(start.size())));
  } while (::FindNextFileW(list, &entry));
  const auto error = ::GetLastError();
  ::FindClose(list);
  if (error != ERROR_NO_MORE_FILES) return std::unexpected(win::win_error(error));
  return names;
}

std::expected<LocalPort, std::error_code> bind_local(std::string_view space, std::string_view name,
                                                     bool concurrent) {
  if (owner().empty()) return std::unexpected(std::make_error_code(std::errc::permission_denied));
  const auto acl = std::format(L"O:{}D:P(A;;GA;;;{})", owner(), owner());
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1,
                                                              &descriptor, nullptr))
    return std::unexpected(last_win_error());
  SECURITY_ATTRIBUTES security{.nLength = sizeof(SECURITY_ATTRIBUTES),
                               .lpSecurityDescriptor = descriptor,
                               .bInheritHandle = FALSE};
  const auto path = address(space, name);
  const auto create = [&](DWORD flags) {
    return own(::CreateNamedPipeW(
        path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | flags,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        concurrent ? 2 : 1, 16 * 1024, 16 * 1024, 100, &security));
  };
  LocalPort port{.endpoint = create(FILE_FLAG_FIRST_PIPE_INSTANCE)};
  if (concurrent && port.endpoint.get() != -1) port.second = create(0);
  const DWORD error = ::GetLastError();
  ::LocalFree(descriptor);
  if (port.endpoint.get() == -1) {
    if (error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY)
      return std::unexpected(std::make_error_code(std::errc::address_in_use));
    return std::unexpected(win::win_error(error));
  }
  if (concurrent && port.second.get() == -1) return std::unexpected(win::win_error(error));
  return port;
}

void listen_local(const Fd& endpoint, std::stop_token stop,
                  FunctionRef<std::string(std::string_view)> respond) {
  const HANDLE handle = handle_of(endpoint);
  while (!stop.stop_requested()) {
    Pipe pipe(handle, stop);
    if (pipe.accept() && peer(handle, true)) {
      if (const auto request = pipe.receive(kMaxLocalRequest)) {
        // DisconnectNamedPipe would discard unread bytes. A bounded acknowledgement
        // avoids FlushFileBuffers, which can wait forever for a stopped client.
        if (pipe.send(respond(*request), kMaxLocalAnswer)) pipe.wait_for_ack();
      }
    }
    ::DisconnectNamedPipe(handle);
  }
}

void close_local(LocalPort& port) {
  port.second = Fd();
  port.endpoint = Fd();
}

std::expected<LocalAnswer, std::error_code> ask_local(std::string_view space, std::string_view name,
                                                      std::string_view request, int expected_pid,
                                                      std::uint64_t expected_start) {
  if (owner().empty()) return std::unexpected(std::make_error_code(std::errc::permission_denied));
  const auto path = address(space, name);
  const auto until = Clock::now() + std::chrono::seconds(3);
  Fd endpoint;
  while (true) {
    endpoint = own(::CreateFileW(
        path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    if (endpoint.get() != -1) break;
    const DWORD error = ::GetLastError();
    if (error == ERROR_FILE_NOT_FOUND)
      return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    if (error != ERROR_PIPE_BUSY || Clock::now() >= until)
      return std::unexpected(win::win_error(error));
    ::WaitNamedPipeW(path.c_str(), 50);
  }
  const HANDLE handle = handle_of(endpoint);
  auto identity = peer(handle, false);
  if (!identity) return std::unexpected(std::make_error_code(std::errc::permission_denied));
  if (expected_pid && (identity->pid != expected_pid || identity->started != expected_start))
    return std::unexpected(std::make_error_code(std::errc::no_such_process));
  Pipe pipe(handle, {});
  if (!pipe.send(request, kMaxLocalRequest))
    return std::unexpected(std::make_error_code(std::errc::io_error));
  identity->body = pipe.receive(kMaxLocalAnswer);
  if (identity->body) (void)pipe.acknowledge();
  return std::move(*identity);
}

}  // namespace maior::os
