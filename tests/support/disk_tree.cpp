#include "support/disk_tree.h"

#if defined(_WIN32)
#include <windows.h>
#include <winioctl.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <format>
#include <map>
#include <random>
#include <stdexcept>
#include <system_error>

#include "scan/os.h"
#include "util/json.h"

namespace maior::test {
namespace {

namespace fs = std::filesystem;

[[noreturn]] void fail(std::string_view what, std::string_view path, int error = errno) {
  throw std::system_error(error, std::generic_category(),
                          std::format("{} {}", what, path.substr(0, 200)));
}

#if !defined(_WIN32)
class Fd {
 public:
  explicit Fd(int fd) : fd_(fd) {}
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  ~Fd() {
    if (fd_ >= 0) ::close(fd_);
  }
  [[nodiscard]] int get() const { return fd_; }

 private:
  int fd_;
};

constexpr int kDirFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif

bool is_below(std::string_view path, std::string_view folder) {
  return folder.empty() ||
         (path.size() > folder.size() && path.starts_with(folder) && path[folder.size()] == '/');
}

std::string_view shape_name(Shape shape) {
  switch (shape) {
    case Shape::file:
      return "file";
    case Shape::dir:
      return "dir";
    case Shape::symlink:
      return "symlink";
  }
  return "?";
}

#if !defined(_WIN32)
// Owner access to every folder, then remove: both by descriptor, so depth does not matter.
void remove_inside(int dir_fd) {
  DIR* dir = ::fdopendir(::dup(dir_fd));
  if (dir == nullptr) return;
  std::vector<std::pair<std::string, bool>> names;
  while (const dirent* entry = ::readdir(dir)) {
    const std::string_view name = entry->d_name;
    if (name == "." || name == "..") continue;
    names.emplace_back(name, entry->d_type == DT_DIR);
  }
  ::closedir(dir);
  for (const auto& [name, is_dir] : names) {
    if (is_dir) {
      [[maybe_unused]] const int opened_up =
          ::fchmodat(dir_fd, name.c_str(), S_IRWXU, AT_SYMLINK_NOFOLLOW);
      const int child = ::openat(dir_fd, name.c_str(), kDirFlags);
      if (child >= 0) {
        remove_inside(child);
        ::close(child);
      }
      ::unlinkat(dir_fd, name.c_str(), AT_REMOVEDIR);
    } else {
      ::unlinkat(dir_fd, name.c_str(), 0);
    }
  }
}

#endif

}  // namespace

const DiskEntry& DiskManifest::at(std::string_view path) const {
  for (const DiskEntry& entry : entries) {
    if (entry.path == path) return entry;
  }
  throw std::out_of_range(std::format("not in the manifest: {}", path));
}

bool DiskManifest::has(std::string_view path) const {
  return std::ranges::any_of(entries, [&](const DiskEntry& e) { return e.path == path; });
}

std::vector<const DiskEntry*> DiskManifest::tagged(std::string_view tag) const {
  std::vector<const DiskEntry*> found;
  for (const DiskEntry& entry : entries) {
    if (entry.tag == tag) found.push_back(&entry);
  }
  return found;
}

DiskTotals DiskManifest::totals(std::string_view below) const {
  // The link of each file that carries its sizes: the smallest visible path.
  std::map<std::uint64_t, const DiskEntry*> first_link;
  for (const DiskEntry& entry : entries) {
    if (!entry.visible || entry.shape == Shape::dir) continue;
    auto [it, added] = first_link.emplace(entry.inode, &entry);
    if (!added && entry.path < it->second->path) it->second = &entry;
  }
  // These fixtures create full data-only clones, with no later writes.
  std::map<std::uint64_t, std::vector<std::uint64_t>> clones;
  for (const DiskEntry& entry : entries) {
    if (!entry.visible || entry.clone_of.empty()) continue;
    const auto source = at(entry.clone_of).inode;
    auto& group = clones[source];
    if (group.empty() && first_link.contains(source)) group.push_back(source);
    group.push_back(entry.inode);
  }
  std::map<std::uint64_t, std::uint64_t> shares;
  for (auto& [source, group] : clones) {
    std::ranges::sort(group);
    const auto bytes = first_link.at(group.front())->allocated;
    for (std::size_t i = 0; i < group.size(); ++i)
      shares[group[i]] = bytes / group.size() + (i < bytes % group.size());
  }
  DiskTotals totals;
  totals.allocated = below.empty() ? root_allocated : at(below).allocated;
  for (const DiskEntry& entry : entries) {
    if (!entry.visible || !is_below(entry.path, below)) continue;
    if (entry.shape == Shape::dir) {
      ++totals.dirs;
      totals.allocated += entry.allocated;
      continue;
    }
    ++totals.files;
    if (first_link.at(entry.inode) != &entry) continue;
    totals.logical += entry.logical;
    totals.allocated += shares.contains(entry.inode) ? shares.at(entry.inode) : entry.allocated;
  }
  return totals;
}

std::string DiskManifest::json() const {
  JsonWriter out;
  out.begin_object();
  out.key("root");
  out.string(root.generic_string());
  const DiskTotals all = totals();
  out.key("totals");
  out.begin_object();
  out.key("files");
  out.integer(all.files);
  out.key("dirs");
  out.integer(all.dirs);
  out.key("logical");
  out.integer(all.logical);
  out.key("allocated");
  out.integer(all.allocated);
  out.end_object();
  out.key("skipped");
  out.begin_array();
  for (const std::string& reason : skipped) out.string(reason);
  out.end_array();
  out.key("entries");
  out.begin_array();
  for (const DiskEntry& entry : entries) {
    out.begin_object();
    out.key("path");
    out.string(entry.path);
    out.key("shape");
    out.string(shape_name(entry.shape));
    out.key("logical");
    out.integer(entry.logical);
    out.key("allocated");
    out.integer(entry.allocated);
    out.key("modified");
    if (entry.modified) {
      out.signed_integer(*entry.modified);
    } else {
      out.null();
    }
    out.key("tag");
    out.string(entry.tag);
    out.key("visible");
    out.boolean(entry.visible);
    out.end_object();
  }
  out.end_array();
  out.end_object();
  return out.text() + "\n";
}

#if !defined(_WIN32)

DiskTreeMaker::DiskTreeMaker(fs::path root) : root_(std::move(root)) {
  root_fd_ = ::open(root_.c_str(), kDirFlags);
  if (root_fd_ < 0) fail("cannot open", root_.native());
}

DiskTreeMaker::~DiskTreeMaker() {
  if (cached_fd_ >= 0) ::close(cached_fd_);
  if (root_fd_ >= 0) ::close(root_fd_);
}

int DiskTreeMaker::parent_fd(std::string_view path, std::string_view* name) {
  const std::size_t slash = path.rfind('/');
  const std::string_view folder = slash == std::string_view::npos ? "" : path.substr(0, slash);
  *name = slash == std::string_view::npos ? path : path.substr(slash + 1);
  if (folder.empty()) return root_fd_;
  if (cached_fd_ >= 0 && folder == cached_dir_) return cached_fd_;
  // Below the cached folder: walk on from it. Each step down a deep chain stays one openat.
  const bool below = cached_fd_ >= 0 && is_below(folder, cached_dir_);
  int fd = ::dup(below ? cached_fd_ : root_fd_);
  std::size_t start = below ? cached_dir_.size() + 1 : 0;
  while (start <= folder.size()) {
    const std::size_t end = std::min(folder.find('/', start), folder.size());
    const std::string part(folder.substr(start, end - start));
    const int next = ::openat(fd, part.c_str(), kDirFlags);
    const int error = errno;
    ::close(fd);
    if (next < 0) fail("cannot open folder", folder, error);
    fd = next;
    start = end + 1;
  }
  if (cached_fd_ >= 0) ::close(cached_fd_);
  cached_fd_ = fd;
  cached_dir_ = folder;
  return fd;
}

void DiskTreeMaker::dir(std::string_view path, std::string_view tag) {
  make_parents(path);
  std::string_view name;
  const int parent = parent_fd(path, &name);
  if (::mkdirat(parent, std::string(name).c_str(), 0755) != 0) fail("cannot make folder", path);
  dirs_.emplace(path);
  record(path, Shape::dir, 0, tag);
}

void DiskTreeMaker::write_data(int fd, std::uint64_t offset, std::uint64_t size) {
  static const auto kPattern = [] {
    std::array<char, 64 * 1024> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<char>(i % 251 + 1);
    return bytes;
  }();
  while (size > 0) {
    const std::size_t chunk = std::min<std::uint64_t>(size, kPattern.size());
    const ssize_t written = ::pwrite(fd, kPattern.data(), chunk, static_cast<off_t>(offset));
    if (written <= 0) fail("cannot write", std::to_string(fd));
    offset += static_cast<std::uint64_t>(written);
    size -= static_cast<std::uint64_t>(written);
  }
}

bool DiskTreeMaker::try_file(std::string_view path, std::uint64_t size, std::string_view why,
                             std::string_view tag) {
  make_parents(path);
  std::string_view name;
  const int parent = parent_fd(path, &name);
  const int fd = ::openat(parent, std::string(name).c_str(),
                          O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (fd < 0) {
    if (why.empty()) fail("cannot make file", path);
    skip(std::format("{} ({})", why, std::generic_category().message(errno)));
    return false;
  }
  const Fd owned(fd);
  write_data(fd, 0, size);
  record(path, Shape::file, size, tag);
  return true;
}

void DiskTreeMaker::sparse(std::string_view path, std::uint64_t size, std::string_view tag) {
  file(path, 0, tag);
  std::string_view name;
  // parent_fd sets name, so it runs first (the order of arguments is not fixed).
  const int parent = parent_fd(path, &name);
  const Fd fd(::openat(parent, std::string(name).c_str(), O_WRONLY | O_CLOEXEC));
  if (fd.get() < 0) fail("cannot open", path);
  write_data(fd.get(), size - 1, 1);
  entries_.back().logical = size;
}

void DiskTreeMaker::holes(std::string_view path, std::uint64_t size, std::string_view tag) {
  constexpr std::uint64_t kData = 64 * 1024;
  file(path, kData, tag);
  std::string_view name;
  // parent_fd sets name, so it runs first (the order of arguments is not fixed).
  const int parent = parent_fd(path, &name);
  const Fd fd(::openat(parent, std::string(name).c_str(), O_WRONLY | O_CLOEXEC));
  if (fd.get() < 0) fail("cannot open", path);
  write_data(fd.get(), size - kData, kData);
  entries_.back().logical = size;
}

void DiskTreeMaker::symlink(std::string_view path, std::string_view target, std::string_view tag) {
  make_parents(path);
  std::string_view name;
  const int parent = parent_fd(path, &name);
  if (::symlinkat(std::string(target).c_str(), parent, std::string(name).c_str()) != 0) {
    fail("cannot make link", path);
  }
  record(path, Shape::symlink, target.size(), tag);
}

void DiskTreeMaker::hard_link(std::string_view path, std::string_view existing) {
  make_parents(path);
  std::string_view existing_name;
  const Fd from(::dup(parent_fd(existing, &existing_name)));
  const std::string from_name(existing_name);
  std::string_view name;
  const int parent = parent_fd(path, &name);
  if (::linkat(from.get(), from_name.c_str(), parent, std::string(name).c_str(), 0) != 0) {
    fail("cannot make hard link", path);
  }
  const DiskEntry& source = [&]() -> const DiskEntry& {
    for (const DiskEntry& e : entries_) {
      if (e.path == existing) return e;
    }
    throw std::out_of_range(std::string(existing));
  }();
  record(path, Shape::file, source.logical, "hard-link");
}

bool DiskTreeMaker::clone(std::string_view path, std::string_view existing) {
  make_parents(path);
  std::string_view existing_name;
  const Fd from(::dup(parent_fd(existing, &existing_name)));
  const std::string from_name(existing_name);
  std::string_view name;
  const int parent = parent_fd(path, &name);
  if (const auto cloned = os::clone_at(from.get(), from_name, parent, std::string(name)); !cloned) {
    skip(std::format("clone {} ({})", path, cloned.error().message()));
    return false;
  }
  std::uint64_t logical = 0;
  for (const DiskEntry& e : entries_) {
    if (e.path == existing) logical = e.logical;
  }
  record(path, Shape::file, logical, "clone");
  entries_.back().clone_of = existing;
  return true;
}

void DiskTreeMaker::lock(std::string_view path) { locked_.emplace_back(path); }

DiskManifest DiskTreeMaker::finish() && {
  for (const auto& [path, seconds] : times_) {
    std::string_view name;
    const int parent = parent_fd(path, &name);
    const timespec time{.tv_sec = seconds, .tv_nsec = 0};
    const std::array times{time, time};
    if (::utimensat(parent, std::string(name).c_str(), times.data(), AT_SYMLINK_NOFOLLOW) != 0) {
      fail("cannot set the time of", path);
    }
    for (DiskEntry& entry : entries_) {
      if (entry.path == path) entry.modified = seconds;
    }
  }
  for (DiskEntry& entry : entries_) {
    std::string_view name;
    const int parent = parent_fd(entry.path, &name);
    struct stat st{};
    if (::fstatat(parent, std::string(name).c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
      fail("cannot lstat", entry.path);
    }
    entry.allocated = static_cast<std::uint64_t>(st.st_blocks) * 512;
    entry.inode = st.st_ino;
    if (entry.shape != Shape::dir) entry.logical = static_cast<std::uint64_t>(st.st_size);
    for (const std::string& folder : locked_) {
      if (is_below(entry.path, folder)) entry.visible = false;
    }
  }
  struct stat root_stat{};
  if (::fstat(root_fd_, &root_stat) != 0) fail("cannot stat", root_.native());
  // Deepest first: an outer locked folder would hide the inner one.
  std::ranges::sort(locked_, std::greater{}, &std::string::size);
  for (const std::string& path : locked_) {
    std::string_view name;
    const int parent = parent_fd(path, &name);
    if (::fchmodat(parent, std::string(name).c_str(), 0, AT_SYMLINK_NOFOLLOW) != 0) {
      fail("cannot lock", path);
    }
  }
  DiskManifest manifest{
      .root = root_,
      .root_allocated = static_cast<std::uint64_t>(root_stat.st_blocks) * 512,
      .entries = std::move(entries_),
      .skipped = std::move(skipped_),
  };
  return manifest;
}

void remove_tree(const fs::path& root) {
  ::chmod(root.c_str(), S_IRWXU);
  const int fd = ::open(root.c_str(), kDirFlags);
  if (fd < 0) return;
  remove_inside(fd);
  ::close(fd);
  ::rmdir(root.c_str());
}

#else

// Windows: the same tree through \\?\ paths, so that the length of a path does not matter. No file
// modes. Symlinks, clones and locks are skipped.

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

[[noreturn]] void fail_windows(std::string_view what, std::string_view path,
                               DWORD error = ::GetLastError()) {
  throw std::system_error(static_cast<int>(error), std::system_category(),
                          std::format("{} {}", what, path.substr(0, 200)));
}

// The UTF-16 form of a name; nullopt for bytes that are not UTF-8.
std::optional<std::wstring> wide_of(std::string_view text) {
  if (text.empty()) return std::wstring();
  const int size = static_cast<int>(text.size());
  const int count =
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
  if (count <= 0) return std::nullopt;
  std::wstring wide(static_cast<std::size_t>(count), L'\0');
  ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(), count);
  return wide;
}

std::wstring long_form(const fs::path& path) {
  std::wstring text = fs::absolute(path).native();
  if (text.starts_with(LR"(\\?\)")) return text;
  return LR"(\\?\)" + text;
}

// The entry itself: a link is not followed, a folder can be opened.
Handle open_entry(const std::wstring& path, DWORD access) {
  return Handle(::CreateFileW(
      path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}

void write_pattern(HANDLE file, std::uint64_t offset, std::uint64_t size, std::string_view path) {
  static const auto kPattern = [] {
    std::array<char, 64 * 1024> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<char>(i % 251 + 1);
    return bytes;
  }();
  const LARGE_INTEGER start{.QuadPart = static_cast<LONGLONG>(offset)};
  if (!::SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) fail_windows("cannot seek", path);
  while (size > 0) {
    const auto chunk = static_cast<DWORD>(std::min<std::uint64_t>(size, kPattern.size()));
    DWORD written = 0;
    if (!::WriteFile(file, kPattern.data(), chunk, &written, nullptr) || written == 0) {
      fail_windows("cannot write", path);
    }
    size -= written;
  }
}

void set_sparse(HANDLE file, std::string_view path) {
  DWORD returned = 0;
  if (!::DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr)) {
    fail_windows("cannot make sparse", path);
  }
}

}  // namespace

DiskTreeMaker::DiskTreeMaker(fs::path root) : root_(std::move(root)) {
  if (!fs::is_directory(root_)) fail("cannot open", root_.generic_string(), ENOENT);
}

DiskTreeMaker::~DiskTreeMaker() = default;

namespace {

// The \\?\ path of an entry below the root; nullopt when the name is not UTF-8.
std::optional<std::wstring> entry_path(const fs::path& root, std::string_view path) {
  auto relative = wide_of(path);
  if (!relative) return std::nullopt;
  std::ranges::replace(*relative, L'/', L'\\');
  return long_form(root) + L"\\" + *relative;
}

// Windows does not allow these in a name: control characters and <>:"\|?*.
bool windows_refuses(std::string_view path) {
  return std::ranges::any_of(path, [](char c) {
    return (c > 0 && c < 32) || std::string_view(R"(<>:"\|?*)").contains(c);
  });
}

}  // namespace

void DiskTreeMaker::dir(std::string_view path, std::string_view tag) {
  if (windows_refuses(path)) {
    skip(std::format("folder {} (a name that Windows does not allow)", path));
    return;
  }
  make_parents(path);
  const auto full = entry_path(root_, path);
  if (!full) fail("not UTF-8", path, EILSEQ);
  if (!::CreateDirectoryW(full->c_str(), nullptr)) fail_windows("cannot make folder", path);
  dirs_.emplace(path);
  record(path, Shape::dir, 0, tag);
}

void DiskTreeMaker::write_data(int, std::uint64_t, std::uint64_t) {}

bool DiskTreeMaker::try_file(std::string_view path, std::uint64_t size, std::string_view why,
                             std::string_view tag) {
  if (windows_refuses(path)) {
    skip(std::format("{} (a name that Windows does not allow)", why.empty() ? path : why));
    return false;
  }
  make_parents(path);
  const auto full = entry_path(root_, path);
  if (!full) {
    if (why.empty()) fail("not UTF-8", path, EILSEQ);
    skip(std::format("{} (not UTF-8, no name on Windows)", why));
    return false;
  }
  const Handle file(::CreateFileW(full->c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) {
    const DWORD error = ::GetLastError();
    if (why.empty()) fail_windows("cannot make file", path, error);
    skip(std::format("{} ({})", why, std::system_category().message(static_cast<int>(error))));
    return false;
  }
  write_pattern(file.get(), 0, size, path);
  record(path, Shape::file, size, tag);
  return true;
}

void DiskTreeMaker::sparse(std::string_view path, std::uint64_t size, std::string_view tag) {
  if (!try_file(path, 0, {}, tag)) return;
  const Handle file(open_entry(*entry_path(root_, path), GENERIC_WRITE));
  if (file.get() == INVALID_HANDLE_VALUE) fail_windows("cannot open", path);
  set_sparse(file.get(), path);
  write_pattern(file.get(), size - 1, 1, path);
  entries_.back().logical = size;
}

void DiskTreeMaker::holes(std::string_view path, std::uint64_t size, std::string_view tag) {
  constexpr std::uint64_t kData = 64 * 1024;
  file(path, kData, tag);
  const Handle file(open_entry(*entry_path(root_, path), GENERIC_WRITE));
  if (file.get() == INVALID_HANDLE_VALUE) fail_windows("cannot open", path);
  set_sparse(file.get(), path);
  write_pattern(file.get(), size - kData, kData, path);
  entries_.back().logical = size;
}

void DiskTreeMaker::symlink(std::string_view path, std::string_view, std::string_view) {
  skip(std::format("symlink {} (needs Developer Mode on Windows)", path));
}

void DiskTreeMaker::hard_link(std::string_view path, std::string_view existing) {
  make_parents(path);
  const auto source = entry_path(root_, existing);
  const auto link = entry_path(root_, path);
  if (!source || !link) fail("not UTF-8", path, EILSEQ);
  if (!::CreateHardLinkW(link->c_str(), source->c_str(), nullptr))
    fail_windows("cannot make hard link", path);
  // finish() gets the length and identity of each name from its file handle.
  record(path, Shape::file, 0, "hard-link");
}

bool DiskTreeMaker::clone(std::string_view path, std::string_view) {
  skip(std::format("clone {} (not on Windows)", path));
  return false;
}

// What the preset hides in the folder stays visible: it is no longer "hidden".
void DiskTreeMaker::lock(std::string_view path) {
  skip(std::format("lock {} (no file modes on Windows)", path));
  for (DiskEntry& entry : entries_) {
    if (entry.tag == "hidden" && is_below(entry.path, path)) entry.tag.clear();
  }
}

DiskManifest DiskTreeMaker::finish() && {
  for (const auto& [path, seconds] : times_) {
    const Handle entry(open_entry(*entry_path(root_, path), FILE_WRITE_ATTRIBUTES));
    // 100 ns ticks since 1601; a time before 1601 is cut there.
    const auto ticks = static_cast<std::uint64_t>(
        std::max<std::int64_t>(seconds + 11'644'473'600, 0) * 10'000'000);
    const FILETIME time{.dwLowDateTime = static_cast<DWORD>(ticks),
                        .dwHighDateTime = static_cast<DWORD>(ticks >> 32)};
    if (entry.get() == INVALID_HANDLE_VALUE || !::SetFileTime(entry.get(), nullptr, &time, &time)) {
      fail_windows("cannot set the time of", path);
    }
    for (DiskEntry& made : entries_) {
      if (made.path == path) made.modified = seconds;
    }
  }
  const auto facts = [](const std::wstring& path, std::string_view shown) {
    const Handle entry(open_entry(path, FILE_READ_ATTRIBUTES));
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_STANDARD_INFO standard{};
    if (entry.get() == INVALID_HANDLE_VALUE || !::GetFileInformationByHandle(entry.get(), &info) ||
        !::GetFileInformationByHandleEx(entry.get(), FileStandardInfo, &standard,
                                        sizeof(standard))) {
      fail_windows("cannot read", shown);
    }
    return std::pair(info, standard);
  };
  // A folder has the size that the listing of its parent gives it (0 on NTFS), as in the scan;
  // the blocks of its own index are not counted. The root has its own size, as in the scan.
  std::map<std::string, std::uint64_t, std::less<>> listed_dirs;
  const auto note_dirs_in = [&](const std::string& folder) {
    // The \\?\ form: a name may end in a space or a dot.
    const auto dir =
        os::Dir::open(fs::path(folder.empty() ? long_form(root_) : *entry_path(root_, folder)));
    if (!dir) fail("cannot open", folder, dir.error().value());
    os::EntryBuffer buffer(os::EntryBuffer::kDefaultSize);
    (void)dir->read_entries(buffer, [&](const std::expected<os::Entry, os::EntryError>& entry) {
      if (!entry || entry->kind != os::Kind::dir) return;
      const std::string name(entry->name);
      listed_dirs[folder.empty() ? name : folder + "/" + name] = entry->allocated;
    });
  };
  note_dirs_in("");
  for (const DiskEntry& entry : entries_) {
    if (entry.shape == Shape::dir) note_dirs_in(entry.path);
  }
  for (DiskEntry& entry : entries_) {
    const auto [info, standard] = facts(*entry_path(root_, entry.path), entry.path);
    entry.allocated = entry.shape == Shape::dir
                          ? listed_dirs.at(entry.path)
                          : static_cast<std::uint64_t>(standard.AllocationSize.QuadPart);
    entry.inode = (std::uint64_t{info.nFileIndexHigh} << 32) | info.nFileIndexLow;
    if (entry.shape != Shape::dir) {
      entry.logical = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
    }
  }
  const auto [root_info, root_standard] = facts(long_form(root_), root_.generic_string());
  DiskManifest manifest{
      .root = root_,
      .root_allocated = static_cast<std::uint64_t>(root_standard.AllocationSize.QuadPart),
      .entries = std::move(entries_),
      .skipped = std::move(skipped_),
  };
  return manifest;
}

void remove_tree(const fs::path& root) {
  std::error_code ignored;
  fs::remove_all(fs::path(long_form(root)), ignored);
}

#endif

void DiskTreeMaker::record(std::string_view path, Shape shape, std::uint64_t logical,
                           std::string_view tag) {
  entries_.push_back(DiskEntry{
      .path = std::string(path), .shape = shape, .logical = logical, .tag = std::string(tag)});
}

void DiskTreeMaker::make_parents(std::string_view path) {
  std::size_t slash = path.find('/');
  while (slash != std::string_view::npos) {
    const std::string_view folder = path.substr(0, slash);
    if (!dirs_.contains(std::string(folder))) dir(folder);
    slash = path.find('/', slash + 1);
  }
}

void DiskTreeMaker::file(std::string_view path, std::uint64_t size, std::string_view tag) {
  (void)try_file(path, size, {}, tag);
}

void DiskTreeMaker::modified(std::string_view path, std::int64_t seconds) {
  times_.emplace_back(path, seconds);
}

void DiskTreeMaker::skip(std::string reason) { skipped_.push_back(std::move(reason)); }

DiskTree::DiskTree(std::string_view preset, const PresetOptions& options) {
  std::random_device random;
  for (int attempt = 0; dir_.empty(); ++attempt) {
    auto candidate = fs::temp_directory_path() / std::format("maior-tree-{:08x}", random());
    if (fs::create_directory(candidate)) dir_ = std::move(candidate);
    if (attempt == 100) throw std::runtime_error("cannot create a temp directory");
  }
  try {
    manifest_ = make_preset(preset, fs::canonical(dir_), options);
  } catch (...) {
    remove_tree(dir_);
    throw;
  }
}

DiskTree::~DiskTree() { remove_tree(dir_); }

fs::path DiskTree::path(std::string_view relative) const { return root() / relative; }

}  // namespace maior::test
