// clang-format off
#include "scan/windows_mft.h"
#include <shellapi.h>
#include <winioctl.h>
// clang-format on

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>

#include "scan/windows_mft_scope.h"

namespace maior::os::win {
namespace {

bool launch_argument(std::wstring_view path) {
  constexpr std::wstring_view prefix = LR"(\\.\pipe\maior-)";
  if (!path.starts_with(prefix)) return false;
  path.remove_prefix(prefix.size());
  constexpr std::wstring_view hex = L"0123456789abcdef";
  return path.size() == 16 + 6 + 32 && path.substr(16, 6) == L"-ntfs-" &&
         path.substr(0, 16).find_first_not_of(hex) == path.npos &&
         path.substr(22).find_first_not_of(hex) == path.npos;
}

// Accept only an ordinary process of this user in the same interactive session.
// The pipe client cannot lend its elevated token to the server.
std::optional<Fd> caller(HANDLE pipe) {
  ULONG pid = 0;
  if (!::GetNamedPipeServerProcessId(pipe, &pid) || !pid) return {};
  Fd process = own(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
  if (::WaitForSingleObject(handle_of(process), 0) != WAIT_TIMEOUT) return {};
  std::array<wchar_t, 32768> image{};
  DWORD length = static_cast<DWORD>(image.size());
  auto self = executable_path();
  if (!self || !::QueryFullProcessImageNameW(handle_of(process), 0, image.data(), &length))
    return {};
  auto expected = self->parent_path() / L"maior.exe";
  if (::_wcsicmp(expected.c_str(), image.data())) return {};
  DWORD here = 0, there = 0;
  if (!::ProcessIdToSessionId(::GetCurrentProcessId(), &here) ||
      !::ProcessIdToSessionId(pid, &there) || !here || here != there)
    return {};
  HANDLE other = nullptr, me = nullptr;
  if (!::OpenProcessToken(handle_of(process), TOKEN_QUERY | TOKEN_DUPLICATE, &other)) return {};
  const Fd token = own(other);
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &me)) return {};
  const Fd mine = own(me);
  DWORD bytes = 0;
  TOKEN_ELEVATION elevation{};
  if (!::GetTokenInformation(other, TokenElevation, &elevation, sizeof(elevation), &bytes) ||
      elevation.TokenIsElevated ||
      !::GetTokenInformation(me, TokenElevation, &elevation, sizeof(elevation), &bytes) ||
      !elevation.TokenIsElevated)
    return {};
  alignas(TOKEN_USER) std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> a{}, b{};
  if (!::GetTokenInformation(other, TokenUser, a.data(), static_cast<DWORD>(a.size()), &bytes) ||
      !::GetTokenInformation(me, TokenUser, b.data(), static_cast<DWORD>(b.size()), &bytes) ||
      !::EqualSid(reinterpret_cast<TOKEN_USER*>(a.data())->User.Sid,
                  reinterpret_cast<TOKEN_USER*>(b.data())->User.Sid))
    return {};
  HANDLE duplicate = nullptr;
  if (!::DuplicateToken(other, SecurityImpersonation, &duplicate)) return {};
  return own(duplicate);
}

class Answer {
 public:
  explicit Answer(NtfsChannel& pipe) : pipe_(pipe) {}
  bool add(const mft::Frame& frame, std::string_view name) {
    if (name.size() != frame.size || frame.size > mft::kMaxName) return false;
    if (size_ + sizeof(frame) + name.size() > buffer_.size() && !flush()) return false;
    std::memcpy(buffer_.data() + size_, &frame, sizeof(frame));
    size_ += sizeof(frame);
    if (!name.empty()) {
      std::memcpy(buffer_.data() + size_, name.data(), name.size());
      size_ += frame.size;
    }
    return true;
  }
  bool finish(const mft::ReaderReport* report) {
    // A failed attempt can return its timings but never a complete tree.
    if ((!report || report->outcome == mft::ReaderExit::success) && !flush()) return false;
    const std::uint32_t end = 0;
    return pipe_.write(&end, sizeof(end)) && (!report || pipe_.write(report, sizeof(*report)));
  }

 private:
  bool flush() {
    if (!pipe_.write(&size_, sizeof(size_)) || !pipe_.write(buffer_.data(), size_)) return false;
    size_ = 0;
    return true;
  }
  NtfsChannel& pipe_;
  std::array<char, 64 * 1024> buffer_{};
  std::uint32_t size_ = 0;
};

// The volume read bypasses the file-system cache. Ask NTFS for the live name,
// parent, identity and update sequence before using any cached record sizes.
bool reconcile(HANDLE volume, mft::Catalog& catalog, FunctionRef<bool()> stop) {
  MFT_ENUM_DATA_V0 query{};
  query.HighUsn = std::numeric_limits<USN>::max();
  std::vector<std::byte> bytes(1024 * 1024);
  std::size_t count = 0;
  constexpr auto header = offsetof(USN_RECORD_V2, FileName);
  while (!stop()) {
    DWORD length = 0;
    if (!::DeviceIoControl(volume, FSCTL_ENUM_USN_DATA, &query, sizeof(query), bytes.data(),
                           static_cast<DWORD>(bytes.size()), &length, nullptr)) {
      return ::GetLastError() == ERROR_HANDLE_EOF && count > 0;
    }
    const auto previous = query.StartFileReferenceNumber;
    if (length < sizeof(previous) || length > bytes.size()) return false;
    std::memcpy(&query.StartFileReferenceNumber, bytes.data(), sizeof(previous));
    if (query.StartFileReferenceNumber <= previous) return false;
    for (std::size_t at = sizeof(previous); at < length;) {
      if (length - at < header || ++count > mft::kMaxEntries) return false;
      USN_RECORD_V2 entry{};
      std::memcpy(&entry, bytes.data() + at, header);
      const auto size = entry.RecordLength;
      if (size < header || size > length - at || entry.MajorVersion != 2 ||
          entry.FileNameOffset < header || entry.FileNameLength % 2 || entry.FileNameLength > 510 ||
          entry.FileNameOffset + static_cast<std::size_t>(entry.FileNameLength) > size)
        return false;
      std::array<char16_t, 255> name;
      std::memcpy(name.data(), bytes.data() + at + entry.FileNameOffset, entry.FileNameLength);
      catalog.observe(entry.FileReferenceNumber, entry.ParentFileReferenceNumber, entry.Usn,
                      std::u16string_view(name.data(), entry.FileNameLength / 2),
                      (entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                      (entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
      at += size;
    }
  }
  return false;
}

using mft::ReaderExit;
ReaderExit run(const wchar_t* name) {
  if (!launch_argument(name)) return ReaderExit::channel;
  const Fd connection = own(::CreateFileW(
      name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
      FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
  const auto endpoint = handle_of(connection);
  auto token = caller(endpoint);
  if (!token) return ReaderExit::channel;
  NtfsChannel channel(endpoint, {});
  mft::Request request{};
  if (!channel.read(&request, sizeof(request)) || request.path_size > mft::kMaxRoot)
    return ReaderExit::channel;
  std::string root(request.path_size, '\0');
  if (!channel.read(root.data(), root.size()) || !mft::valid_request(request, root) ||
      !::ImpersonateLoggedOnUser(handle_of(*token)))
    return ReaderExit::channel;
  channel.begin_scan(request.measurement);
  if (!local_ntfs(root)) return ReaderExit::volume;
  auto selected = Dir::open(root);
  if (!selected) return ReaderExit::scope;
  auto info = selected->info();
  if (!info || info->file_id != request.root_id || info->dev != request.volume)
    return ReaderExit::scope;
  const auto drive = static_cast<wchar_t>(root.front());
  const auto device = std::format(LR"(\\.\{}:)", drive);
  // Only this open needs elevation. No path supplied by the caller is opened elevated.
  if (!::RevertToSelf()) return ReaderExit::channel;
  const Fd volume = own(::CreateFileW(device.c_str(), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
  if (!::ImpersonateLoggedOnUser(handle_of(*token)) || volume.get() == -1)
    return ReaderExit::volume;
  NTFS_VOLUME_DATA_BUFFER data{};
  DWORD done = 0;
  if (!::DeviceIoControl(handle_of(volume), FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &data,
                         sizeof(data), &done, nullptr) ||
      done < sizeof(data) || data.VolumeSerialNumber.LowPart != static_cast<DWORD>(request.volume))
    return ReaderExit::geometry;
  const mft::Geometry geometry{
      .record_size = data.BytesPerFileRecordSegment,
      .cluster_size = data.BytesPerCluster,
      .sector_size = data.BytesPerSector,
      .valid_length = static_cast<std::uint64_t>(data.MftValidDataLength.QuadPart),
      .serial = static_cast<std::uint64_t>(data.VolumeSerialNumber.QuadPart),
      .total_clusters = static_cast<std::uint64_t>(data.TotalClusters.QuadPart),
      .mft_start_lcn = static_cast<std::uint64_t>(data.MftStartLcn.QuadPart)};
  MEMORYSTATUSEX available{};
  available.dwLength = sizeof(available);
  if (!::GlobalMemoryStatusEx(&available) || !geometry.record_size ||
      geometry.valid_length / geometry.record_size > available.ullAvailPhys / 320)
    return ReaderExit::memory;
  const auto stop = [&] {
    DWORD waiting = 0;
    return channel.stopped() ||
           !::PeekNamedPipe(endpoint, nullptr, 0, nullptr, &waiting, nullptr) || waiting != 0;
  };
  mft::Catalog catalog;
  const auto read = [&](std::uint64_t offset,
                        std::span<std::byte> bytes) -> std::expected<void, std::string> {
    const auto limit = geometry.total_clusters * geometry.cluster_size;
    if (offset > limit || bytes.size() > limit - offset || bytes.size() > 4 * 1024 * 1024 || stop())
      return std::unexpected("outside volume");
    OVERLAPPED at{};
    at.Offset = static_cast<DWORD>(offset);
    at.OffsetHigh = static_cast<DWORD>(offset >> 32);
    DWORD actual = 0;
    if (!::ReadFile(handle_of(volume), bytes.data(), static_cast<DWORD>(bytes.size()), &actual,
                    &at) ||
        actual != bytes.size())
      return std::unexpected("volume unavailable");
    return {};
  };
  Answer answer(channel);
  mft::ReaderReport report;
  const bool measuring = request.measurement != mft::Measurement::none;
  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  const auto lap = [&] {
    const auto now = Clock::now();
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - start).count();
    start = now;
    return static_cast<std::uint64_t>(us);
  };
  const auto finish = [&](ReaderExit status) {
    if (channel.expired()) return ReaderExit::timeout;
    report.outcome = status;
    if ((measuring || status == ReaderExit::success) &&
        !answer.finish(measuring ? &report : nullptr))
      return channel.expired() ? ReaderExit::timeout : ReaderExit::channel;
    return status;
  };
  const bool table = catalog.load(geometry, read, stop);
  report.table_us = lap();
  report.layout = catalog.layout();
  if (!table) return finish(catalog.failure());
  const bool index = reconcile(handle_of(volume), catalog, stop);
  report.index_us = lap();
  if (!index) return finish(ReaderExit::index);
  const bool sent = send_scope(
      request, root, catalog,
      [&](const mft::Frame& frame, std::string_view child) { return answer.add(frame, child); },
      stop, measuring ? &report : nullptr);
  report.scope_us = lap();
  return finish(sent ? ReaderExit::success : ReaderExit::scope);
}
}  // namespace
}  // namespace maior::os::win

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  ::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
  int count = 0;
  auto args = ::CommandLineToArgvW(::GetCommandLineW(), &count);
  auto status = maior::mft::ReaderExit::failed;
  try {
    if (args && count == 2) status = maior::os::win::run(args[1]);
  } catch (const std::bad_alloc&) {
    status = maior::mft::ReaderExit::memory;
  } catch (...) {
    status = maior::mft::ReaderExit::failed;
  }
  if (args) ::LocalFree(args);
  return static_cast<int>(status);
}
