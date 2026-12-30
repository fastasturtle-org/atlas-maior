// clang-format off
#include "scan/windows_util.h"
// clang-format on

#include <aclapi.h>
#include <psapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <new>

#include "scan/os.h"
#include "scan/windows_drive_review.h"
#include "util/path_root.h"
#include "util/saturate.h"

#ifndef FILE_OPEN_REPARSE_POINT
#define FILE_OPEN_REPARSE_POINT 0x00200000
#endif
#ifndef FILE_OPEN_FOR_BACKUP_INTENT
#define FILE_OPEN_FOR_BACKUP_INTENT 0x00004000
#endif

namespace maior::os {

namespace win {

std::wstring to_wide(std::string_view text) {
  if (text.empty()) return {};
  const int size = static_cast<int>(text.size());
  const int count = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
  std::wstring wide(static_cast<std::size_t>(std::max(count, 0)), L'\0');
  if (count > 0) ::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, wide.data(), count);
  return wide;
}

std::string to_utf8(std::wstring_view text) {
  if (text.empty()) return {};
  const int size = static_cast<int>(text.size());
  const int count =
      ::WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
  std::string utf8(static_cast<std::size_t>(std::max(count, 0)), '\0');
  if (count > 0) {
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), size, utf8.data(), count, nullptr, nullptr);
  }
  return utf8;
}

std::string tree_path(std::wstring_view path) {
  std::string text = to_utf8(path);
  std::ranges::replace(text, '\\', '/');
  return text;
}

std::wstring long_path(const std::filesystem::path& path, std::error_code& error) {
  // Already in the long form: as it is, so a name may end in a space or a dot.
  if (path.native().starts_with(LR"(\\?\)")) return path.native();
  // GetFullPathNameW: '/' becomes '\', "." and ".." go.
  const std::filesystem::path full = std::filesystem::absolute(path, error);
  if (error) return {};
  const std::wstring& text = full.native();
  if (text.starts_with(LR"(\\?\)") || text.starts_with(LR"(\\.\)")) return text;
  if (text.starts_with(LR"(\\)")) return LR"(\\?\UNC\)" + text.substr(2);
  return LR"(\\?\)" + text;
}

}  // namespace win

namespace {

using win::errno_code;
using win::handle_of;
using win::last_win_error;
using win::win_error;

constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr ACCESS_MASK kDirAccess = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE;

constexpr bool nt_success(NTSTATUS status) { return status >= 0; }

std::error_code nt_error(NTSTATUS status) { return win_error(::RtlNtStatusToDosError(status)); }

std::uint64_t to_unsigned(const LARGE_INTEGER& value) {
  return static_cast<std::uint64_t>(std::max<LONGLONG>(value.QuadPart, 0));
}

std::int32_t device_of(DWORD serial) { return static_cast<std::int32_t>(serial); }

enum class DriveOpen { normal, inspect, remove };

// Opens an entry of the directory by its name, relative to the directory handle, so the length of
// the whole path does not matter. A reparse point is opened itself, never what it names; the open
// reads no file data, so a cloud file stays in the cloud.
std::expected<Fd, std::error_code> open_relative(HANDLE dir, std::string_view name,
                                                 ACCESS_MASK access, ULONG options,
                                                 DriveOpen operation = DriveOpen::normal) {
  // The target walk opens one component at a time. Never accept a path,
  // a parent reference or a named stream as a relative entry.
  if (name.empty() || name == "." || name == ".." ||
      name.find_first_of("/\\:") != std::string_view::npos ||
      name.find('\0') != std::string_view::npos) {
    return std::unexpected(errno_code(EINVAL));
  }
  // A directory entry fits in 255 UTF-16 units. Convert ordinary components
  // in one call, keeping the longer path for other callers.
  std::array<wchar_t, 256> local;
  std::wstring longer;
  wchar_t* data = local.data();
  std::size_t count = 0;
  if (name.size() <= local.size()) {
    const int converted =
        ::MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), data,
                              static_cast<int>(local.size()));
    if (!converted) return std::unexpected(last_win_error());
    count = static_cast<std::size_t>(converted);
  } else {
    longer = win::to_wide(name);
    if (longer.size() * sizeof(wchar_t) > 0xFFFE) return std::unexpected(errno_code(ENAMETOOLONG));
    count = longer.size();
    data = longer.data();
  }
  const auto bytes = static_cast<USHORT>(count * sizeof(wchar_t));
  UNICODE_STRING object_name{.Length = bytes, .MaximumLength = bytes, .Buffer = data};
  OBJECT_ATTRIBUTES attributes{};
  InitializeObjectAttributes(&attributes, &object_name, OBJ_CASE_INSENSITIVE, dir, nullptr);
  IO_STATUS_BLOCK io{};
  HANDLE handle = nullptr;
  const DWORD share =
      operation == DriveOpen::remove ? FILE_SHARE_READ | FILE_SHARE_WRITE : kShareAll;
  if (operation == DriveOpen::normal) options |= FILE_OPEN_FOR_BACKUP_INTENT;
  const NTSTATUS status =
      ::NtCreateFile(&handle, access | SYNCHRONIZE, &attributes, &io, nullptr, 0, share, FILE_OPEN,
                     options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, nullptr, 0);
  if (!nt_success(status)) return std::unexpected(nt_error(status));
  return win::own(handle);
}

struct HandleFacts {
  BY_HANDLE_FILE_INFORMATION info{};
  FILE_STANDARD_INFO standard{};
  DWORD reparse_tag = 0;
};

std::expected<HandleFacts, std::error_code> facts_of(HANDLE handle) {
  HandleFacts facts;
  if (!::GetFileInformationByHandle(handle, &facts.info) ||
      !::GetFileInformationByHandleEx(handle, FileStandardInfo, &facts.standard,
                                      sizeof(facts.standard))) {
    return std::unexpected(last_win_error());
  }
  if ((facts.info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (!::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag))) {
      return std::unexpected(last_win_error());
    }
    facts.reparse_tag = tag.ReparseTag;
  }
  return facts;
}

Kind kind_of(DWORD attributes, DWORD reparse_tag) {
  if (win::is_link(attributes, reparse_tag)) return Kind::symlink;
  return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? Kind::dir : Kind::file;
}

std::uint64_t file_id_of(const BY_HANDLE_FILE_INFORMATION& info) {
  return (std::uint64_t{info.nFileIndexHigh} << 32) | info.nFileIndexLow;
}

// Is the handle a link (O_NOFOLLOW)? Asked only when the attributes say reparse point.
std::expected<bool, std::error_code> is_link_handle(HANDLE handle) {
  FILE_ATTRIBUTE_TAG_INFO tag{};
  if (!::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag))) {
    return std::unexpected(last_win_error());
  }
  return win::is_link(tag.FileAttributes, tag.ReparseTag);
}

// For a reparse point the listing gives the tag in EaSize.
Entry entry_of(const FILE_ID_BOTH_DIR_INFO& info, std::int32_t dev) {
  const DWORD tag = (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ? info.EaSize : 0;
  const Kind kind = kind_of(info.FileAttributes, tag);
  const bool dir = kind == Kind::dir;
  return Entry{
      .kind = kind,
      .dev = dev,
      .file_id = static_cast<std::uint64_t>(info.FileId.QuadPart),
      // The listing has no link count. The walk resolves repeated file IDs.
      .link_count = 1,
      .allocated = to_unsigned(info.AllocationSize),
      .logical = dir ? 0 : to_unsigned(info.EndOfFile),
      .created = win::unix_time(info.CreationTime.QuadPart),
      .modified = win::unix_time(info.LastWriteTime.QuadPart),
  };
}

std::expected<void, std::error_code> write_all(HANDLE handle, std::string_view text) {
  while (!text.empty()) {
    const auto chunk = static_cast<DWORD>(std::min<std::size_t>(text.size(), 1u << 30));
    DWORD written = 0;
    if (!::WriteFile(handle, text.data(), chunk, &written, nullptr)) {
      return std::unexpected(last_win_error());
    }
    if (!written) return std::unexpected(errno_code(EIO));
    text.remove_prefix(written);
  }
  return {};
}

}  // namespace

std::expected<void, std::error_code> write_all(const Fd& fd, std::string_view text) {
  return write_all(handle_of(fd), text);
}

std::string_view system_name() { return "Windows"; }

EntryBuffer::EntryBuffer(std::size_t size)
    : words_((std::max<std::size_t>(size, 4096) + 7) / sizeof(std::uint64_t)) {}

std::span<std::byte> EntryBuffer::bytes() { return std::as_writable_bytes(std::span(words_)); }

// Follows a link at the path itself: the root may be a link to the tree.
std::expected<Dir, std::error_code> Dir::open(const std::filesystem::path& path) {
  if (path.empty() || path.native().find(L'\0') != std::wstring::npos) {
    return std::unexpected(errno_code(EINVAL));
  }
  std::error_code error;
  const std::wstring full = win::long_path(path, error);
  if (error) return std::unexpected(error);
  Fd handle = win::own(::CreateFileW(full.c_str(), kDirAccess, kShareAll, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (handle.get() == -1) return std::unexpected(last_win_error());
  BY_HANDLE_FILE_INFORMATION info{};
  if (!::GetFileInformationByHandle(handle_of(handle), &info)) {
    return std::unexpected(last_win_error());
  }
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    return std::unexpected(errno_code(ENOTDIR));
  }
  Dir dir(std::move(handle));
  dir.dev_ = device_of(info.dwVolumeSerialNumber);
  return dir;
}

// Probes of named places are not built for Windows yet: no read, so no fact.
std::expected<std::string, std::error_code> Dir::read_head_at(const char*, std::size_t,
                                                              std::int32_t) const {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

void stop_dataless_downloads_of_thread() {}

void run_thread_at_full_speed() {}

std::expected<Dir, std::error_code> Dir::open_at(const char* name) const {
  auto handle = open_relative(handle_of(fd_), name, kDirAccess, FILE_DIRECTORY_FILE);
  if (!handle) return std::unexpected(handle.error());
  const auto link = is_link_handle(handle_of(*handle));
  if (!link) return std::unexpected(link.error());
  // A link to a folder is not a folder here, as with O_DIRECTORY | O_NOFOLLOW on Linux.
  if (*link) return std::unexpected(errno_code(ENOTDIR));
  Dir dir(std::move(*handle));
  dir.dev_ = dev_;
  return dir;
}

std::expected<DirInfo, std::error_code> Dir::info() const {
  const auto facts = facts_of(handle_of(fd_));
  if (!facts) return std::unexpected(facts.error());
  return DirInfo{.dev = device_of(facts->info.dwVolumeSerialNumber),
                 .file_id = file_id_of(facts->info),
                 .allocated = to_unsigned(facts->standard.AllocationSize),
                 .created = win::unix_time(facts->info.ftCreationTime),
                 .modified = win::unix_time(facts->info.ftLastWriteTime)};
}

// One call fills the buffer with records of names, sizes, times, attributes and file ids.
std::expected<void, std::error_code> Dir::read_entries(EntryBuffer& buffer,
                                                       EntryCallback callback) const {
  const std::span<std::byte> bytes = buffer.bytes();
  const auto size = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u << 30));
  // A name is at most 255 UTF-16 units, each at most 3 bytes of UTF-8.
  std::array<char, 1024> name_buffer;
  while (true) {
    if (!::GetFileInformationByHandleEx(handle_of(fd_), FileIdBothDirectoryInfo, bytes.data(),
                                        size)) {
      const DWORD error = ::GetLastError();
      if (error == ERROR_NO_MORE_FILES) return {};
      return std::unexpected(win_error(error));
    }
    std::size_t pos = 0;
    while (true) {
      if (pos + sizeof(FILE_ID_BOTH_DIR_INFO) > size) return std::unexpected(errno_code(EIO));
      const auto* info = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(bytes.data() + pos);
      const std::wstring_view wide(info->FileName, info->FileNameLength / sizeof(wchar_t));
      if (wide != L"." && wide != L"..") {
        std::size_t ascii = 0;
        while (ascii < wide.size() && ascii < name_buffer.size() && wide[ascii] < 128) {
          name_buffer[ascii] = static_cast<char>(wide[ascii]);
          ++ascii;
        }
        const int count =
            ascii == wide.size()
                ? static_cast<int>(ascii)
                : ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                        name_buffer.data(), static_cast<int>(name_buffer.size()),
                                        nullptr, nullptr);
        if (count <= 0) {
          callback(std::unexpected(EntryError{.error = last_win_error()}));
        } else {
          Entry entry = entry_of(*info, dev_);
          entry.name = std::string_view(name_buffer.data(), static_cast<std::size_t>(count));
          callback(entry);
        }
      }
      if (info->NextEntryOffset == 0) break;
      pos += info->NextEntryOffset;
    }
  }
}

// Windows lists the whole directory: a stop or the limit only cuts what the caller sees.
std::expected<void, std::error_code> Dir::read_names(
    std::size_t limit, FunctionRef<bool(std::string_view, Kind)> callback) const {
  EntryBuffer buffer;
  std::size_t count = 0;
  bool more = true;
  return read_entries(buffer, [&](const std::expected<Entry, EntryError>& entry) {
    if (!entry || !more || count >= limit) return;
    ++count;
    more = callback(entry->name, entry->kind);
  });
}

std::expected<Entry, std::error_code> Dir::lstat_at(std::string_view name) const {
  const auto handle = open_relative(handle_of(fd_), name, FILE_READ_ATTRIBUTES, 0);
  if (!handle) return std::unexpected(handle.error());
  const auto facts = facts_of(handle_of(*handle));
  if (!facts) return std::unexpected(facts.error());
  const Kind kind = kind_of(facts->info.dwFileAttributes, facts->reparse_tag);
  const bool dir = kind == Kind::dir;
  return Entry{
      .kind = kind,
      .dev = device_of(facts->info.dwVolumeSerialNumber),
      .file_id = file_id_of(facts->info),
      .link_count = dir ? 1u : static_cast<std::uint32_t>(facts->info.nNumberOfLinks),
      .allocated = to_unsigned(facts->standard.AllocationSize),
      .logical = dir ? 0 : to_unsigned(facts->standard.EndOfFile),
      .created = win::unix_time(facts->info.ftCreationTime),
      .modified = win::unix_time(facts->info.ftLastWriteTime),
  };
}

std::expected<Entry, std::error_code> Dir::stat_at(const std::string& name) const {
  return lstat_at(name);
}

namespace {

bool reserved_folder(std::wstring_view name) {
  if (name.empty() || name.front() == L'$' || name.back() == L'.' || name.back() == L' ')
    return true;
  const auto same = [name](std::wstring_view other) {
    return ::CompareStringOrdinal(name.data(), static_cast<int>(name.size()), other.data(),
                                  static_cast<int>(other.size()), TRUE) == CSTR_EQUAL;
  };
  for (const auto* protected_name :
       {L"Windows", L"Windows.old", L"Users", L"Documents and Settings", L"Program Files",
        L"Program Files (x86)", L"Program Files (Arm)", L"ProgramData",
        L"System Volume Information", L"Recovery", L"Boot", L"EFI", L"PerfLogs", L"WinREAgent",
        L"Config.Msi", L"MSOCache", L"WindowsApps", L"WpSystem", L"WUDownloadCache"}) {
    if (same(protected_name)) return true;
  }
  // Also cover a non-default system installation or relocated profile directory.
  static const auto known = [] {
    std::vector<std::wstring> roots;
    for (const auto* folder : {&FOLDERID_Windows, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86,
                               &FOLDERID_ProgramData, &FOLDERID_UserProfiles, &FOLDERID_Profile}) {
      PWSTR raw = nullptr;
      if (SUCCEEDED(::SHGetKnownFolderPath(*folder, KF_FLAG_DONT_VERIFY, nullptr, &raw))) {
        const std::filesystem::path relative = std::filesystem::path(raw).relative_path();
        if (!relative.empty()) roots.push_back(relative.begin()->native());
      }
      ::CoTaskMemFree(raw);
    }
    return roots;
  }();
  return std::ranges::any_of(known, same);
}

constexpr auto kUnverified = std::unexpected(DriveRefusal::unverified);

struct FolderOwners {
  alignas(TOKEN_USER) std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> storage{};
  PSID account = nullptr;
  PSID owner = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;

  ~FolderOwners() {
    if (descriptor) ::LocalFree(descriptor);
  }

  bool read(HANDLE folder) {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    const Fd guard = win::own(token);
    DWORD bytes = 0;
    if (!::GetTokenInformation(token, TokenUser, storage.data(), static_cast<DWORD>(storage.size()),
                               &bytes))
      return false;
    account = reinterpret_cast<const TOKEN_USER*>(storage.data())->User.Sid;
    const DWORD status = ::GetSecurityInfo(folder, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                                           &owner, nullptr, nullptr, nullptr, &descriptor);
    return status == ERROR_SUCCESS && owner && ::IsValidSid(owner) && account &&
           ::IsValidSid(account);
  }
};

std::optional<HandleFacts> ordinary_folder(HANDLE folder, std::wstring_view name, std::int32_t dev,
                                           bool direct) {
  const auto facts = facts_of(folder);
  if (!facts || facts->standard.DeletePending || facts->standard.Directory == FALSE)
    return std::nullopt;
  constexpr DWORD excluded = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_HIDDEN |
                             FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE;
  if ((facts->info.dwFileAttributes & excluded) != 0 ||
      device_of(facts->info.dwVolumeSerialNumber) != dev || !file_id_of(facts->info))
    return std::nullopt;

  // Reject DOS aliases, lossy names and a lookup that resolved to a different case.
  alignas(FILE_NAME_INFO) std::array<std::byte, 4096> storage{};
  if (!::GetFileInformationByHandleEx(folder, FileNameInfo, storage.data(),
                                      static_cast<DWORD>(storage.size())))
    return std::nullopt;
  const auto* info = reinterpret_cast<const FILE_NAME_INFO*>(storage.data());
  const std::wstring_view full(info->FileName, info->FileNameLength / sizeof(wchar_t));
  if (full.substr(full.rfind(L'\\') + 1) != name) return std::nullopt;
  if (direct && (!full.starts_with(L'\\') || full.size() != name.size() + 1)) return std::nullopt;
  return *facts;
}

bool account_sid(PSID sid) {
  if (!sid || !::IsValidSid(sid) || *::GetSidSubAuthorityCount(sid) != 5) return false;
  constexpr SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  return std::ranges::equal(::GetSidIdentifierAuthority(sid)->Value, nt.Value) &&
         *::GetSidSubAuthority(sid, 0) == SECURITY_NT_NON_UNIQUE && *::GetSidSubAuthority(sid, 4);
}

std::string sid_text(PSID sid) {
  LPWSTR text = nullptr;
  if (!::ConvertSidToStringSidW(sid, &text)) return {};
  const auto value = win::to_utf8(text);
  ::LocalFree(text);
  return value;
}

SID_NAME_USE account_kind(PSID sid) {
  if (!account_sid(sid)) return SidTypeUnknown;
  wchar_t name[512]{}, domain[512]{};
  DWORD names = 512, domains = 512;
  SID_NAME_USE kind = SidTypeUnknown;
  if (!::LookupAccountSidW(nullptr, sid, name, &names, domain, &domains, &kind) || !*name ||
      !*domain)
    return SidTypeUnknown;
  return kind;
}

std::optional<DriveReview> drive_marker(HANDLE handle, std::int32_t dev, std::wstring_view name) {
  const auto facts = ordinary_folder(handle, name, dev, true);
  if (!facts || !dev) return std::nullopt;
  const auto& created = facts->info.ftCreationTime;
  const auto ticks = (std::uint64_t{created.dwHighDateTime} << 32) | created.dwLowDateTime;
  if (!ticks) return std::nullopt;
  // Do not truncate a volume's longer file identity into the stored 64-bit number.
  const auto id = file_id_of(facts->info);
  FILE_ID_INFO full{};
  if (!::GetFileInformationByHandleEx(handle, FileIdInfo, &full, sizeof(full))) return std::nullopt;
  FILE_ID_128 expected{};
  std::memcpy(expected.Identifier, &id, sizeof(id));
  if (!std::ranges::equal(full.FileId.Identifier, expected.Identifier)) return std::nullopt;

  FolderOwners owners;
  if (!owners.read(handle) || ::EqualSid(owners.account, owners.owner)) return std::nullopt;
  return win::review_identity({dev, id}, ticks, owners.account, owners.owner,
                              account_kind(owners.owner));
}

}  // namespace

std::optional<DriveReview> win::review_identity(FileIdentity id, std::uint64_t creation_ticks,
                                                PSID account, PSID owner, SID_NAME_USE kind) {
  if (!id.dev || !id.file_id || !creation_ticks || !account_sid(account) || !owner ||
      !::IsValidSid(owner) || ::EqualSid(owner, account))
    return std::nullopt;
  if (!::IsWellKnownSid(owner, WinBuiltinAdministratorsSid) &&
      !(account_sid(owner) &&
        (kind == SidTypeUser || kind == SidTypeGroup || kind == SidTypeAlias)))
    return std::nullopt;
  DriveReview result{id, creation_ticks, sid_text(account), sid_text(owner)};
  if (result.account_sid.empty() || result.owner_sid.empty()) return std::nullopt;
  return result;
}

std::expected<FileIdentity, DriveRefusal> Dir::owned_folder_at(std::string_view name) const {
  const auto wide = win::to_wide(name);
  if (win::to_utf8(wide) != name) return kUnverified;
  if (reserved_folder(wide)) return std::unexpected(DriveRefusal::reserved_name);
  const auto handle =
      open_relative(handle_of(fd_), name, FILE_READ_ATTRIBUTES | READ_CONTROL, FILE_DIRECTORY_FILE);
  if (!handle) {
    if (handle.error() == win_error(ERROR_DIRECTORY)) return std::unexpected(DriveRefusal::file);
    return kUnverified;
  }
  const HANDLE folder = handle_of(*handle);
  const auto facts = ordinary_folder(folder, wide, dev_, false);
  FolderOwners owners;
  if (!facts || !owners.read(folder)) return kUnverified;
  if (!::EqualSid(owners.owner, owners.account)) return std::unexpected(DriveRefusal::other_owner);
  return FileIdentity{dev_, file_id_of(facts->info)};
}

bool ReviewedDriveFolder::local_drive(std::string_view root) {
  if (root.size() != 3 || !is_root(root)) return false;
  const wchar_t drive[]{static_cast<wchar_t>(root[0]), L':', L'\\', 0};
  const auto type = ::GetDriveTypeW(drive);
  return type == DRIVE_FIXED || type == DRIVE_REMOVABLE;
}

std::expected<ReviewedDriveFolder, std::error_code> ReviewedDriveFolder::open(const Dir& volume,
                                                                              std::string_view root,
                                                                              std::string_view name,
                                                                              bool for_removal) {
  const auto wide = win::to_wide(name);
  const auto denied = std::unexpected(errno_code(EACCES));
  if (!local_drive(root) || reserved_folder(wide) || win::to_utf8(wide) != name) return denied;
  DWORD flags = 0;
  if (!::GetVolumeInformationByHandleW(handle_of(volume.fd_), nullptr, 0, nullptr, nullptr, &flags,
                                       nullptr, 0) ||
      !(flags & FILE_PERSISTENT_ACLS))
    return denied;
  const DWORD access =
      FILE_READ_ATTRIBUTES | READ_CONTROL | (for_removal ? FILE_LIST_DIRECTORY | DELETE : 0);
  auto handle = open_relative(handle_of(volume.fd_), name, access, FILE_DIRECTORY_FILE,
                              for_removal ? DriveOpen::remove : DriveOpen::inspect);
  if (!handle) return std::unexpected(handle.error());
  auto review = drive_marker(handle_of(*handle), volume.dev_, wide);
  if (!review) return denied;
  return ReviewedDriveFolder(std::move(*handle), std::move(*review), std::string(name),
                             for_removal);
}

bool ReviewedDriveFolder::unchanged() const {
  return drive_marker(handle_of(handle_), review_.identity.dev, win::to_wide(name_)) == review_;
}

std::expected<Dir, std::error_code> ReviewedDriveFolder::enter() const {
  if (!for_removal_ || !unchanged()) return std::unexpected(errno_code(EACCES));
  HANDLE duplicate = nullptr;
  if (!::DuplicateHandle(::GetCurrentProcess(), handle_of(handle_), ::GetCurrentProcess(),
                         &duplicate, kDirAccess, FALSE, 0))
    return std::unexpected(last_win_error());
  Dir dir(win::own(duplicate));
  dir.dev_ = review_.identity.dev;
  return dir;
}

std::expected<void, std::error_code> ReviewedDriveFolder::remove() const {
  if (!for_removal_ || !unchanged()) return std::unexpected(errno_code(EACCES));
  FILE_DISPOSITION_INFO disposition{.DeleteFile = TRUE};
  if (!::SetFileInformationByHandle(handle_of(handle_), FileDispositionInfo, &disposition,
                                    sizeof(disposition)))
    return std::unexpected(last_win_error());
  return {};
}

// Windows has no POSIX owner mode bits. Never change ACLs on a failed delete.
std::expected<OwnerWrite, std::error_code> Dir::add_owner_write() const {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

std::expected<void, std::error_code> Dir::set_mode(unsigned) const {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

Lock Dir::lock_at(const std::string&) const { return Lock::none; }

// As unlinkat: with dir, only a real directory, and it must be empty; without, anything but a
// real directory. A link is removed, never its target. POSIX semantics: the name goes at once,
// even while another process has the file open.
std::expected<void, std::error_code> Dir::remove_at(const std::string& name, bool dir) const {
  const auto handle = open_relative(handle_of(fd_), name, DELETE | FILE_READ_ATTRIBUTES, 0);
  if (!handle) return std::unexpected(handle.error());
  FILE_ATTRIBUTE_TAG_INFO tag{};
  if (!::GetFileInformationByHandleEx(handle_of(*handle), FileAttributeTagInfo, &tag,
                                      sizeof(tag))) {
    return std::unexpected(last_win_error());
  }
  const Kind kind = kind_of(tag.FileAttributes, tag.ReparseTag);
  if (dir && kind != Kind::dir) return std::unexpected(errno_code(ENOTDIR));
  if (!dir && kind == Kind::dir) return std::unexpected(errno_code(EPERM));
  FILE_DISPOSITION_INFO_EX disposition{.Flags = FILE_DISPOSITION_FLAG_DELETE |
                                                FILE_DISPOSITION_FLAG_POSIX_SEMANTICS |
                                                FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
  if (::SetFileInformationByHandle(handle_of(*handle), FileDispositionInfoEx, &disposition,
                                   sizeof(disposition))) {
    return {};
  }
  const DWORD error = ::GetLastError();
  // FAT and older systems know only the plain disposition.
  if (error != ERROR_INVALID_PARAMETER && error != ERROR_NOT_SUPPORTED) {
    return std::unexpected(win_error(error));
  }
  FILE_DISPOSITION_INFO plain{.DeleteFile = TRUE};
  if (!::SetFileInformationByHandle(handle_of(*handle), FileDispositionInfo, &plain,
                                    sizeof(plain))) {
    return std::unexpected(last_win_error());
  }
  return {};
}

std::optional<FileIdentity> identity_of(const std::string& path) {
  if (path.find('\0') != std::string::npos) return std::nullopt;
  std::error_code error;
  const std::wstring full = win::long_path(std::filesystem::path(win::to_wide(path)), error);
  if (error) return std::nullopt;
  const Fd handle = win::own(::CreateFileW(full.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr,
                                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (handle.get() == -1) return std::nullopt;
  BY_HANDLE_FILE_INFORMATION info{};
  if (!::GetFileInformationByHandle(handle_of(handle), &info)) return std::nullopt;
  return FileIdentity{.dev = device_of(info.dwVolumeSerialNumber), .file_id = file_id_of(info)};
}

// The profile folder, such as C:/Users/name, with '/' as the tree has it.
std::optional<std::string> home_directory() {
  PWSTR found = nullptr;
  const HRESULT result = ::SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &found);
  std::optional<std::string> home;
  if (SUCCEEDED(result) && found != nullptr && *found != L'\0') home = win::tree_path(found);
  ::CoTaskMemFree(found);
  return home;
}

// Interrupt time counts the sleep; unbiased interrupt time does not. Both in 100 ns.
Clocks read_clocks() {
  ULONGLONG total = 0;
  ULONGLONG awake = 0;
  ::QueryInterruptTimePrecise(&total);
  ::QueryUnbiasedInterruptTimePrecise(&awake);
  return Clocks{.awake_ns = awake * 100, .total_ns = total * 100};
}

std::tm local_time(std::time_t time) {
  std::tm parts{};
  ::localtime_s(&parts, &time);
  return parts;
}

namespace {

std::uint64_t micros_of(const FILETIME& time) {
  return ((std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime) / 10;
}

}  // namespace

std::expected<Usage, std::error_code> self_usage() {
  FILETIME created{};
  FILETIME exited{};
  FILETIME kernel{};
  FILETIME user{};
  if (!::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user)) {
    return std::unexpected(last_win_error());
  }
  PROCESS_MEMORY_COUNTERS memory{};
  ::K32GetProcessMemoryInfo(::GetCurrentProcess(), &memory, sizeof(memory));
  return Usage{.user_us = micros_of(user),
               .system_us = micros_of(kernel),
               .max_rss = memory.PeakWorkingSetSize};
}

std::optional<std::size_t> performance_cores() { return std::nullopt; }

std::optional<std::string> sysctl_text(const char*) { return std::nullopt; }

std::optional<std::uint64_t> sysctl_number(const char*) { return std::nullopt; }

std::expected<VolumeSpace, std::error_code> volume_space(const char* path) {
  ULARGE_INTEGER available{};
  ULARGE_INTEGER total{};
  if (!::GetDiskFreeSpaceExW(win::to_wide(path).c_str(), &available, &total, nullptr)) {
    return std::unexpected(last_win_error());
  }
  return VolumeSpace{.total = total.QuadPart, .available = available.QuadPart};
}

// NTFS gives its count of file records only to an administrator: the estimate comes from the
// last scan.
std::expected<VolumeNodes, std::error_code> volume_nodes(const char*) {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

// Handles have no small limit.
void raise_open_files_limit() {}

int process_id() { return static_cast<int>(::GetCurrentProcessId()); }

// Only the macOS runner uses it.
unsigned user_id() { return 0; }

std::expected<std::filesystem::path, std::error_code> executable_path() {
  std::wstring path(MAX_PATH, L'\0');
  while (true) {
    const DWORD count = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (count == 0) return std::unexpected(last_win_error());
    if (count < path.size()) {
      path.resize(count);
      return std::filesystem::path(path);
    }
    path.resize(path.size() * 2);
  }
}

// CREATE_NEW: file_exists if it's there, and an existing file is never touched. Windows has no
// file mode: the folders of the profile are already the user's own.
std::expected<void, std::error_code> write_new_file(const std::filesystem::path& path,
                                                    std::string_view text, unsigned) {
  const Fd handle = win::own(::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                           FILE_ATTRIBUTE_NORMAL, nullptr));
  if (handle.get() == -1) {
    const DWORD error = ::GetLastError();
    // A folder at the path gives "access denied"; O_EXCL gives EEXIST for it.
    if (error == ERROR_ACCESS_DENIED &&
        ::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
      return std::unexpected(errno_code(EEXIST));
    }
    return std::unexpected(win_error(error));
  }
  return write_all(handle_of(handle), text);
}

namespace {

// A link is not followed (ELOOP) and a folder is refused (EINVAL). Windows has no file mode: a file
// under the profile is taken as the user's own.
std::expected<std::string, std::error_code> read_user_file(const std::filesystem::path& path,
                                                           std::size_t max_size) {
  const Fd handle =
      win::own(::CreateFileW(path.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (handle.get() == -1) return std::unexpected(last_win_error());
  FILE_ATTRIBUTE_TAG_INFO tag{};
  if (!::GetFileInformationByHandleEx(handle_of(handle), FileAttributeTagInfo, &tag, sizeof(tag))) {
    return std::unexpected(last_win_error());
  }
  if (win::is_link(tag.FileAttributes, tag.ReparseTag)) return std::unexpected(errno_code(ELOOP));
  if ((tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    return std::unexpected(errno_code(EINVAL));
  }
  LARGE_INTEGER size{};
  if (!::GetFileSizeEx(handle_of(handle), &size)) return std::unexpected(last_win_error());
  if (to_unsigned(size) > max_size) return std::unexpected(errno_code(EFBIG));
  auto text = read_all(handle);
  if (text && text->size() > max_size) return std::unexpected(errno_code(EFBIG));
  return text;
}

}  // namespace

std::expected<std::string, std::error_code> read_private_file(const std::filesystem::path& path,
                                                              std::size_t max_size) {
  return read_user_file(path, max_size);
}

std::expected<Fd, std::error_code> lock_private_file(const std::filesystem::path& path, bool wait) {
  Fd fd = win::own(::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                 FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (fd.get() == -1) return std::unexpected(last_win_error());
  BY_HANDLE_FILE_INFORMATION info{};
  if (::GetFileType(handle_of(fd)) != FILE_TYPE_DISK ||
      !::GetFileInformationByHandle(handle_of(fd), &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
      info.nNumberOfLinks != 1) {
    return std::unexpected(errno_code(EPERM));
  }
  OVERLAPPED region{};
  const DWORD flags = LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY);
  if (!::LockFileEx(handle_of(fd), flags, 0, 1, 0, &region)) {
    const DWORD error = ::GetLastError();
    return std::unexpected(error == ERROR_LOCK_VIOLATION ? errno_code(EWOULDBLOCK)
                                                         : win_error(error));
  }
  return fd;
}

std::expected<std::string, std::error_code> read_own_file(const std::filesystem::path& path,
                                                          std::size_t max_size) {
  return read_user_file(path, max_size);
}

namespace {

std::expected<Fd, std::error_code> open_log(const std::filesystem::path& path,
                                            std::uint64_t& size) {
  Fd handle =
      win::own(::CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, kShareAll,
                             nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (handle.get() == -1) return std::unexpected(last_win_error());
  FILE_ATTRIBUTE_TAG_INFO tag{};
  if (!::GetFileInformationByHandleEx(handle_of(handle), FileAttributeTagInfo, &tag, sizeof(tag))) {
    return std::unexpected(last_win_error());
  }
  if (win::is_link(tag.FileAttributes, tag.ReparseTag)) return std::unexpected(errno_code(ELOOP));
  LARGE_INTEGER bytes{};
  if (!::GetFileSizeEx(handle_of(handle), &bytes)) return std::unexpected(last_win_error());
  size = to_unsigned(bytes);
  return handle;
}

}  // namespace

std::expected<void, std::error_code> append_private_file(const std::filesystem::path& path,
                                                         std::string_view text,
                                                         std::uint64_t max_size) {
  std::uint64_t size = 0;
  auto handle = open_log(path, size);
  if (!handle) return std::unexpected(handle.error());
  if (size >= max_size) {
    *handle = Fd();
    std::filesystem::path old = path;
    old += ".1";
    if (!::MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      return std::unexpected(last_win_error());
    }
    handle = open_log(path, size);
    if (!handle) return std::unexpected(handle.error());
  }
  return write_all(handle_of(*handle), text);
}

std::expected<void, std::error_code> clone_at(int, const std::string&, int, const std::string&) {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

namespace {

bool real_parent(const std::filesystem::path& path) {
  const auto attributes = ::GetFileAttributesW(path.parent_path().c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
         !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

// MoveFileEx replaces a link at the path, it does not follow it.
std::expected<void, std::error_code> replace_parts(const std::filesystem::path& path,
                                                   std::span<const std::string_view> parts) {
  std::filesystem::path temp = path;
  temp += std::format(".{}.tmp", ::GetCurrentProcessId());
  ::DeleteFileW(temp.c_str());
  std::error_code error;
  {
    const Fd handle = win::own(::CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                             FILE_ATTRIBUTE_NORMAL, nullptr));
    if (handle.get() == -1) return std::unexpected(last_win_error());
    for (auto part : parts) {
      if (auto written = write_all(handle_of(handle), part); !written) {
        error = written.error();
        break;
      }
    }
  }
  if (!error && !::MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    error = last_win_error();
  }
  if (error) {
    ::DeleteFileW(temp.c_str());
    return std::unexpected(error);
  }
  return {};
}

}  // namespace

std::expected<void, std::error_code> replace_file(const std::filesystem::path& path,
                                                  std::string_view text, unsigned) {
  return replace_parts(path, {&text, 1});
}

bool replace_private_file(const std::filesystem::path& path,
                          std::span<const std::string_view> parts) {
  return real_parent(path) && replace_parts(path, parts);
}

bool forget_private_file(const std::filesystem::path& path) {
  if (real_parent(path) && ::DeleteFileW(path.c_str())) return true;
  const auto error = ::GetLastError();
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// Names go through the wide API and every call takes an error_code: a name outside the code page
// or a failing listing never throws.
bool remove_private_files(const std::filesystem::path& dir,
                          FunctionRef<bool(std::string_view)> take) {
  const auto attributes = ::GetFileAttributesW(dir.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) return true;
  if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
    return false;
  }
  std::error_code error;
  std::filesystem::directory_iterator it(dir, error);
  bool done = !error;
  for (const std::filesystem::directory_iterator end; !error && it != end; it.increment(error)) {
    const std::wstring& path = it->path().native();
    const auto name = win::to_utf8(std::wstring_view(path).substr(path.find_last_of(L"\\/") + 1));
    std::error_code kind;
    if (!take(name) || it->symlink_status(kind).type() == std::filesystem::file_type::directory ||
        kind) {
      continue;
    }
    if (!::DeleteFileW(path.c_str()) && ::GetLastError() != ERROR_FILE_NOT_FOUND) done = false;
  }
  return done && !error;
}

std::expected<Dir, std::error_code> Dir::ssh_folder(const std::filesystem::path& home,
                                                    const std::filesystem::path& relative) {
  auto dir = open(home);
  if (!dir) return std::unexpected(dir.error());
  if (relative.has_root_path()) return std::unexpected(errno_code(EINVAL));
  std::filesystem::path path(".ssh");
  if (!relative.empty()) path /= relative;
  for (const auto& part : path) {
    auto handle =
        open_relative(handle_of(dir->fd_), part.string(), kDirAccess, FILE_DIRECTORY_FILE);
    if (!handle) return std::unexpected(handle.error());
    const auto facts = facts_of(handle_of(*handle));
    if (!facts) return std::unexpected(facts.error());
    if (facts->info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
      return std::unexpected(errno_code(ELOOP));
    dir->fd_ = std::move(*handle);
  }
  return dir;
}

std::expected<std::string, std::error_code> Dir::ssh_file(std::string_view name,
                                                          std::size_t limit) const {
  auto file = open_relative(handle_of(fd_), name, FILE_READ_DATA | FILE_READ_ATTRIBUTES,
                            FILE_NON_DIRECTORY_FILE);
  if (!file) return std::unexpected(file.error());
  const auto facts = facts_of(handle_of(*file));
  if (!facts) return std::unexpected(facts.error());
  if (facts->info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
    return std::unexpected(errno_code(ELOOP));
  const auto size = to_unsigned(facts->standard.EndOfFile);
  if (size > limit) return std::unexpected(errno_code(EFBIG));
  std::string result(static_cast<std::size_t>(size), '\0');
  std::span<char> remaining(result);
  while (!remaining.empty()) {
    const auto count = read_some(*file, remaining);
    if (!count || !*count) return std::unexpected(errno_code(EIO));
    remaining = remaining.subspan(*count);
  }
  return result;
}

// The Unix socket forward is never used by a Windows client.
std::expected<void, std::error_code> own_private_dir(const std::filesystem::path&) {
  return std::unexpected(std::make_error_code(std::errc::not_supported));
}

std::optional<PrivateInput> open_private_input(const std::filesystem::path& path) {
  if (!real_parent(path)) return std::nullopt;
  Fd fd = win::own(::CreateFileW(path.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (fd.get() == -1 || ::GetFileType(handle_of(fd)) != FILE_TYPE_DISK) return std::nullopt;
  BY_HANDLE_FILE_INFORMATION info{};
  if (!::GetFileInformationByHandle(handle_of(fd), &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
      info.nNumberOfLinks != 1)
    return std::nullopt;
  return PrivateInput{std::move(fd), (std::uint64_t{info.nFileSizeHigh} << 32) | info.nFileSizeLow};
}

bool read_exact(const Fd& fd, std::span<std::byte> bytes) {
  while (!bytes.empty()) {
    const auto n = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u << 30));
    DWORD got = 0;
    if (!::ReadFile(handle_of(fd), bytes.data(), n, &got, nullptr) || !got) return false;
    bytes = bytes.subspan(got);
  }
  return true;
}

namespace {

class PageMemory final : public std::pmr::memory_resource {
 private:
  static constexpr std::size_t kSmall = 256 * 1024;

  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    if (bytes < kSmall) return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    void* block = ::VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (block == nullptr) throw std::bad_alloc();
    return block;
  }

  void do_deallocate(void* block, std::size_t bytes, std::size_t alignment) override {
    if (bytes < kSmall) {
      std::pmr::new_delete_resource()->deallocate(block, bytes, alignment);
    } else {
      ::VirtualFree(block, 0, MEM_RELEASE);
    }
  }

  [[nodiscard]] bool do_is_equal(const memory_resource& other) const noexcept override {
    return this == &other;
  }
};

}  // namespace

std::pmr::memory_resource* page_memory() {
  static PageMemory memory;
  return &memory;
}

}  // namespace maior::os
