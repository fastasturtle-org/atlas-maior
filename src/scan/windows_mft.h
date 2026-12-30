#pragma once

#include <optional>
#include <string>

#include "mft/protocol.h"
#include "scan/windows_util.h"

namespace maior::os::win {

void expect_ntfs_reader(std::string_view compiled_digest);
[[nodiscard]] std::wstring ntfs_channel(std::string_view suffix);
[[nodiscard]] bool local_ntfs(std::string_view path);
[[nodiscard]] std::expected<ScanResult, std::string> ntfs_scan(const std::string& path,
                                                               const DirInfo& root,
                                                               const ScanOptions& options);

// An overlapped operation owns its storage until completion, including after cancellation.
class NtfsChannel {
 public:
  NtfsChannel(HANDLE pipe, std::stop_token stop);
  void begin_scan(mft::Measurement mode);
  [[nodiscard]] bool expired() const;
  [[nodiscard]] bool stopped() const;
  bool connect(HANDLE helper);
  bool write(const void* data, std::size_t bytes);
  bool read(void* data, std::size_t bytes);

 private:
  bool transfer(char* data, std::size_t bytes, bool writing);
  bool complete(OVERLAPPED& op, DWORD& size, HANDLE helper);
  HANDLE pipe_;
  std::stop_token stop_;
  ULONGLONG until_;
  Fd event_;
};

}  // namespace maior::os::win
