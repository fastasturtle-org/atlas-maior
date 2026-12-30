// clang-format off
#include "scan/windows_mft.h"
#include <bcrypt.h>
#include <shellapi.h>
// clang-format on

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <random>
#include <thread>

#include "scan/windows_alert.h"

namespace maior::os::win {
namespace {

std::string_view expected_hash;

// Keep the exact file open without write or delete sharing through ShellExecuteEx.
std::optional<Fd> verified_reader(const std::filesystem::path& path) {
  if (expected_hash.size() != 64) return {};
  Fd file = own(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
  BY_HANDLE_FILE_INFORMATION info{};
  if (file.get() == -1 || !::GetFileInformationByHandle(handle_of(file), &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
      info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > 64 * 1024 * 1024)
    return {};
  std::vector<unsigned char> data(info.nFileSizeLow);
  DWORD count = 0;
  if (!::ReadFile(handle_of(file), data.data(), info.nFileSizeLow, &count, nullptr) ||
      count != info.nFileSizeLow)
    return {};
  std::array<unsigned char, 32> digest{};
  if (!BCRYPT_SUCCESS(::BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(), count,
                                   digest.data(), static_cast<ULONG>(digest.size()))))
    return {};
  std::string hex;
  for (const auto b : digest) hex += std::format("{:02x}", b);
  if (hex != expected_hash) return {};
  return std::move(file);
}

bool can_elevate_same_user() {
  HANDLE raw = nullptr;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &raw)) return false;
  const Fd token = own(raw);
  TOKEN_ELEVATION_TYPE type{};
  DWORD size = 0;
  return ::GetTokenInformation(raw, TokenElevationType, &type, sizeof(type), &size) &&
         type == TokenElevationTypeLimited;
}

HWND map_window(std::stop_token stop) {
  const auto* value = std::getenv("MAIOR_DESKTOP_OWNER_HWND");
  if (!value) return nullptr;
  // The child can start scanning just before the picker window becomes visible.
  for (int attempt = 0; attempt < 30 && !stop.stop_requested(); ++attempt) {
    if (HWND window = AlertDialog::owner(value)) return window;
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
  return nullptr;
}

std::optional<std::filesystem::path> helper_path() {
  const auto program = executable_path();
  if (!program) return {};
  std::error_code error;
  auto path = std::filesystem::canonical(*program, error);
  if (error || !path.is_absolute() || ::_wcsicmp(path.filename().c_str(), L"maior.exe")) return {};
  path.replace_filename(L"maior-ntfs.exe");
  const auto attrs = ::GetFileAttributesW(path.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES ||
      (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
    return {};
  return path;
}

// Each block has a length prefix. The pipe never carries a filesystem command.
class Blocks {
 public:
  Blocks(NtfsChannel& pipe, ScanDiagnostics* diagnostics)
      : pipe_(pipe), diagnostics_(diagnostics) {}
  bool read(void* data, std::size_t length) {
    auto* out = static_cast<char*>(data);
    while (length) {
      if (at_ == size_) {
        if (!next_size() || !size_ || !pipe_.read(buffer_.data(), size_)) return false;
        at_ = 0;
      }
      const auto n = std::min<std::size_t>(size_ - at_, length);
      std::memcpy(out, buffer_.data() + at_, n);
      at_ += n;
      out += n;
      length -= n;
    }
    return true;
  }
  bool finished() {
    return at_ == size_ && next_size() && !size_ &&
           (!diagnostics_ || outcome_ == mft::ReaderExit::success);
  }
  std::optional<mft::ReaderExit> outcome() const { return outcome_; }

 private:
  bool next_size() {
    if (!pipe_.read(&size_, sizeof(size_)) || size_ > buffer_.size()) return false;
    if (!size_ && diagnostics_) {
      mft::ReaderReport report;
      if (!pipe_.read(&report, sizeof(report)) || !mft::accept_report(report, *diagnostics_))
        return false;
      outcome_ = report.outcome;
    }
    return true;
  }

  NtfsChannel& pipe_;
  ScanDiagnostics* diagnostics_;
  std::optional<mft::ReaderExit> outcome_;
  std::array<char, 64 * 1024> buffer_{};
  std::size_t at_ = 0;
  std::uint32_t size_ = 0;
};

}  // namespace

void expect_ntfs_reader(std::string_view compiled_digest) { expected_hash = compiled_digest; }

std::expected<ScanResult, std::string> ntfs_scan(const std::string& path, const DirInfo& root,
                                                 const ScanOptions& options) {
  mft::Request request{.root_id = root.file_id,
                       .volume = root.dev,
                       .path_size = static_cast<std::uint32_t>(path.size())};
  auto* metrics = options.diagnostics;
  if (metrics) {
    metrics->stage = "setup";
    request.measurement =
        options.no_mft_timeout ? mft::Measurement::unbounded : mft::Measurement::timed;
  }
  if (!mft::valid_request(request, path) || !local_ntfs(path))
    return std::unexpected("unsupported_volume");
  const auto program = helper_path();
  if (!program) return std::unexpected("reader_missing");
  const auto pinned = verified_reader(*program);
  if (!pinned) return std::unexpected("reader_mismatch");
  if (!can_elevate_same_user()) return std::unexpected("same_account_required");
  std::random_device random;
  std::string key;
  for (int i = 0; i < 4; i++) key += std::format("{:08x}", random());
  auto port = bind_local("ntfs", key);
  if (!port) return std::unexpected("private_channel");
  const auto parent = map_window(options.stop);
  if (options.stop.stop_requested()) return std::unexpected("declined");
  // A rename of an enclosing folder also changes what the path resolves to.
  const auto final = verified_reader(*program);
  if (!final) return std::unexpected("reader_mismatch");
  const auto argument = ntfs_channel(key);
  SHELLEXECUTEINFOW run{};
  run.cbSize = sizeof(run);
  run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  run.hwnd = parent;
  run.lpVerb = L"runas";
  run.lpFile = program->c_str();
  run.lpParameters = argument.c_str();
  run.nShow = SW_HIDE;
  if (options.stop.stop_requested()) return std::unexpected("declined");
  if (metrics) metrics->stage = "approval";
  const auto asking = std::chrono::steady_clock::now();
  const bool launched = ::ShellExecuteExW(&run) && run.hProcess;
  const auto error = launched ? ERROR_SUCCESS : ::GetLastError();
  const auto approved = std::chrono::steady_clock::now();
  const auto approval_ms = std::chrono::duration<double, std::milli>(approved - asking).count();
  if (metrics) metrics->approval_ms = approval_ms;
  if (!launched)
    return std::unexpected(error == ERROR_CANCELLED ? "declined" : "reader_unavailable");
  if (metrics) metrics->stage = "channel";
  const Fd process = own(run.hProcess);
  const auto pipe = handle_of(port->endpoint);
  NtfsChannel channel(pipe, options.stop);
  ULONG client = 0;
  if (!channel.connect(run.hProcess) || !::GetNamedPipeClientProcessId(pipe, &client) || !client ||
      client != ::GetProcessId(run.hProcess) || !channel.write(&request, sizeof(request)) ||
      !channel.write(path.data(), path.size()))
    return std::unexpected("private_channel");
  channel.begin_scan(request.measurement);
  if (metrics) metrics->stage = "reader";
  Blocks blocks(channel, metrics);
  auto result = mft::receive(request, path, root, options,
                             [&](void* data, std::size_t size) { return blocks.read(data, size); });
  if (!result || !blocks.finished()) {
    // Release a reader that may still be writing a response rejected by the decoder.
    ::DisconnectNamedPipe(pipe);
    if (channel.expired()) return std::unexpected("reader_timeout");
    if (const auto outcome = blocks.outcome(); outcome && *outcome != mft::ReaderExit::success)
      return std::unexpected(std::string(mft::failure_code(static_cast<std::uint32_t>(*outcome))));
    if (!options.stop.stop_requested() &&
        ::WaitForSingleObject(run.hProcess, 500) == WAIT_OBJECT_0) {
      DWORD status = 0;
      if (::GetExitCodeProcess(run.hProcess, &status))
        return std::unexpected(std::string(mft::failure_code(status)));
    }
    return std::unexpected("incomplete_metadata");
  }
  if (::WaitForSingleObject(run.hProcess, 3000) != WAIT_OBJECT_0)
    return std::unexpected("reader_timeout");
  DWORD code = 1;
  if (!::GetExitCodeProcess(run.hProcess, &code) || code) return std::unexpected("reader_failed");
  if (metrics &&
      (metrics->indexed_dirs + metrics->listed_dirs + metrics->denied_dirs != result->dirs.size() ||
       metrics->denied_dirs != result->errors.size()))
    return std::unexpected("incomplete_metadata");
  result->approval_ms = approval_ms;
  return std::move(*result);
}

}  // namespace maior::os::win
