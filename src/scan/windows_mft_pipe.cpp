#include <algorithm>
#include <array>

#include "scan/windows_mft.h"

namespace maior::os::win {

bool local_ntfs(std::string_view path) {
  if (path.size() < 3 || path.substr(1, 2) != ":/" ||
      !((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')))
    return false;
  const wchar_t drive[]{static_cast<wchar_t>(path[0]), L':', L'\\', 0};
  wchar_t type[32]{};
  return ::GetDriveTypeW(drive) == DRIVE_FIXED &&
         ::GetVolumeInformationW(drive, nullptr, 0, nullptr, nullptr, nullptr, type, 32) &&
         std::wstring_view(type) == L"NTFS";
}

NtfsChannel::NtfsChannel(HANDLE pipe, std::stop_token stop)
    : pipe_(pipe),
      stop_(std::move(stop)),
      until_(::GetTickCount64() + 180000),
      event_(own(::CreateEventW(nullptr, TRUE, FALSE, nullptr))) {}

void NtfsChannel::begin_scan(mft::Measurement mode) {
  // Both ends keep their setup deadline until the verified request is exchanged.
  if (mode == mft::Measurement::unbounded) until_ = 0;
}

bool NtfsChannel::expired() const { return until_ != 0 && ::GetTickCount64() >= until_; }

bool NtfsChannel::stopped() const {
  return stop_.stop_requested() || expired() || !handle_of(event_);
}

bool NtfsChannel::complete(OVERLAPPED& op, DWORD& size, HANDLE helper) {
  while (!stopped()) {
    const auto status = ::WaitForSingleObject(op.hEvent, 50);
    if (status == WAIT_OBJECT_0) return ::GetOverlappedResult(pipe_, &op, &size, FALSE) != FALSE;
    if (status != WAIT_TIMEOUT || (helper && ::WaitForSingleObject(helper, 0) != WAIT_TIMEOUT))
      break;
  }
  ::CancelIoEx(pipe_, &op);
  (void)::GetOverlappedResult(pipe_, &op, &size, TRUE);
  return false;
}

bool NtfsChannel::connect(HANDLE helper) {
  if (stopped()) return false;
  OVERLAPPED op{};
  op.hEvent = handle_of(event_);
  if (::ConnectNamedPipe(pipe_, &op)) return true;
  DWORD size = 0;
  const DWORD error = ::GetLastError();
  return error == ERROR_PIPE_CONNECTED || (error == ERROR_IO_PENDING && complete(op, size, helper));
}

bool NtfsChannel::transfer(char* data, std::size_t bytes, bool writing) {
  while (bytes > 0 && !stopped()) {
    OVERLAPPED op{};
    op.hEvent = handle_of(event_);
    if (!::ResetEvent(op.hEvent)) return false;
    const auto part = static_cast<DWORD>(std::min<std::size_t>(bytes, 64 * 1024));
    DWORD n = 0;
    const auto ok =
        writing ? ::WriteFile(pipe_, data, part, &n, &op) : ::ReadFile(pipe_, data, part, &n, &op);
    if (!ok && (::GetLastError() != ERROR_IO_PENDING || !complete(op, n, nullptr))) return false;
    if (!n || n > part) return false;
    data += n;
    bytes -= n;
  }
  return !bytes;
}

bool NtfsChannel::write(const void* data, std::size_t bytes) {
  return transfer(static_cast<char*>(const_cast<void*>(data)), bytes, true);
}

bool NtfsChannel::read(void* data, std::size_t bytes) {
  return transfer(static_cast<char*>(data), bytes, false);
}

}  // namespace maior::os::win
