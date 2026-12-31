#include "scan/windows_desktop.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <system_error>

#include "scan/windows_desktop_process.h"
#include "util/json_value.h"
#include "util/parse_count.h"
#include "util/path_root.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
constexpr std::string_view kPrefix = "http://127.0.0.1:";
constexpr std::string_view kToken = "/#token=";
constexpr std::size_t kMaxEvent = 256 * 1024;

std::wstring environment_for(HWND parent) {
  constexpr std::wstring_view key = L"MAIOR_DESKTOP_OWNER_HWND=";
  const auto free_environment = [](wchar_t* data) { ::FreeEnvironmentStringsW(data); };
  std::unique_ptr<wchar_t, decltype(free_environment)> current(::GetEnvironmentStringsW());
  if (!current) return {};
  std::vector<std::wstring> entries;
  for (const wchar_t* entry = current.get(); *entry; entry += std::wcslen(entry) + 1) {
    if (::_wcsnicmp(entry, key.data(), key.size()) != 0) entries.emplace_back(entry);
  }
  entries.push_back(std::format(L"{}{}", key, reinterpret_cast<std::uintptr_t>(parent)));
  std::ranges::sort(entries, [](const auto& a, const auto& b) {
    return ::CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
  });
  std::wstring block;
  for (const auto& entry : entries) {
    block += entry;
    block += L'\0';
  }
  block += L'\0';
  return block;
}

std::optional<std::string> helper_path() {
  const auto exe = executable_path();
  if (!exe) return std::nullopt;
  std::error_code error;
  const auto folder = fs::canonical(*exe, error).parent_path();
  if (error || !folder.is_absolute()) return std::nullopt;
  const auto child = folder / L"maior.exe";
  if (!fs::is_regular_file(fs::symlink_status(child, error))) return std::nullopt;
  const auto path = fs::canonical(child, error);
  if (error || path.parent_path() != folder) return std::nullopt;
  return to_utf8(path.native());
}

}  // namespace

std::optional<std::string> startup_origin(std::string_view url) {
  if (!url.starts_with(kPrefix)) return std::nullopt;
  const auto slash = url.find('/', kPrefix.size());
  if (slash == url.npos || !url.substr(slash).starts_with(kToken)) return std::nullopt;
  const auto digits = url.substr(kPrefix.size(), slash - kPrefix.size());
  const auto port = parse_count(digits);
  if (!port || !*port || *port > 65535 || digits.front() == '0') return std::nullopt;
  const auto token = url.substr(slash + kToken.size());
  if (token.size() < 32 || token.size() > 256 || !std::ranges::all_of(token, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               c == '_' || c == '-';
      }))
    return std::nullopt;
  return std::string(url.substr(0, slash));
}

std::optional<PageSource> page_source(std::string_view origin, std::string_view url) {
  if (origin.empty() || !url.starts_with(origin)) return std::nullopt;
  const auto tail = url.substr(origin.size());
  if (tail != "/" && !tail.starts_with("/#") && !tail.starts_with("/?")) return std::nullopt;
  // The fragment can contain a startup token or a private path. Keep only the route kind.
  const auto hash = tail.find('#');
  return hash != tail.npos && tail.substr(hash).starts_with("#@") ? PageSource::ssh
                                                                  : PageSource::local;
}

std::optional<WindowEvent> startup_event(std::string_view text, std::string_view root) {
  const auto data = parse_json(text);
  if (!data || !data->object()) return std::nullopt;
  JsonFields fields(&*data);
  const auto event = fields.text("event");
  const auto tree = fields.text("tree");
  const auto path = fields.text("root_path");
  if (!fields.ok() || tree.empty() || path != root || !full_path(path)) return std::nullopt;
  if (event == "reused" && data->object()->size() == 3)
    return WindowEvent{.kind = WindowEvent::Kind::reused, .root = path};
  const auto url = fields.text("url");
  if (event != "ready" || data->object()->size() != 4 || !startup_origin(url)) return std::nullopt;
  return WindowEvent{.kind = WindowEvent::Kind::ready, .root = path, .url = url};
}

std::vector<std::wstring> picker_places(std::wstring_view profile, DWORD drives,
                                        FunctionRef<UINT(LPCWSTR)> type,
                                        FunctionRef<bool(LPCWSTR)> ready) {
  std::vector<std::wstring> places;
  if (!profile.empty()) places.emplace_back(profile);
  wchar_t root[] = L"A:\\";
  for (DWORD i = 0; i < 26; ++i) {
    if (!(drives & (1UL << i))) continue;
    root[0] = static_cast<wchar_t>(L'A' + i);
    const auto kind = type(root);
    if ((kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE) && ready(root)) places.emplace_back(root);
  }
  return places;
}

std::vector<std::string> window_arguments(const std::string& program, const std::string& root,
                                          WindowLaunch launch) {
  std::vector<std::string> argv{program, "serve", "--desktop"};
  if (launch == WindowLaunch::picker) argv.emplace_back("--allow-delete");
  argv.insert(argv.end(), {"--", root});
  return argv;
}

WindowHelper::~WindowHelper() { (void)close(); }

bool WindowHelper::start(HWND parent, const std::string& root, WindowLaunch launch,
                         const Spawn& spawn) {
  if (!parent || !full_path(root) || process_.get() != -1) return false;
  const auto program = helper_path();
  if (!program) return false;
  const auto argv = window_arguments(*program, root, launch);
  auto environment = environment_for(parent);
  if (environment.empty()) return false;
  try {
    // Secure a reader before creating a process. It waits here for the process
    // handle and pipe, including a partial launch that supplied only the handle.
    const std::lock_guard lock(mutex_);
    reader_ =
        std::jthread([this, parent, root](std::stop_token stop) { monitor(stop, parent, root); });
    auto child = spawn(argv, environment.data(), process_);
    if (child) {
      input_ = std::move(child->input);
      output_ = std::move(child->output);
      return true;
    }
  } catch (const std::system_error&) {
    // A failed launch leaves the active map in place.
  }
  if (process_.get() == -1 && reader_.joinable()) reader_.join();
  return false;
}

void WindowHelper::monitor(std::stop_token stop, HWND parent, std::string_view root) {
  Fd output;
  {
    const std::lock_guard lock(mutex_);
    output = std::move(output_);
  }
  if (output.get() != -1) {
    try {
      read(stop, parent, root, output);
      if (!stop.stop_requested()) post(parent, {.kind = WindowEvent::Kind::closed});
    } catch (...) {
      if (!stop.stop_requested()) ::PostMessageW(parent, kViewFailed, id_, 0);
    }
    output = Fd();
  }
  // The helper may still be shutting down after its last event. Keep
  // the wait on this thread, even when the map has already changed.
  clean_ = process_.get() == -1 || wait_for_exit();
}

void WindowHelper::read(std::stop_token stop, HWND parent, std::string_view root,
                        const Fd& output) {
  std::string pending;
  std::array<char, 4096> buffer{};
  bool first = true;
  while (!stop.stop_requested()) {
    const auto count = read_some(output, buffer, stop);
    if (!count || !*count) break;
    pending.append(buffer.data(), *count);
    if (pending.size() > kMaxEvent) break;
    std::size_t end;
    while ((end = pending.find('\n')) != pending.npos) {
      std::string_view line = std::string_view(pending).substr(0, end);
      if (line.ends_with('\r')) line.remove_suffix(1);
      if (first) {
        auto event = startup_event(line, root);
        if (!event) return;
        post(parent, std::move(*event));
        first = false;
      } else {
        const auto data = parse_json(line);
        if (!data || !data->object() || data->object()->size() != 1 ||
            JsonFields(&*data).text("event") != "focus")
          return;
        post(parent, {.kind = WindowEvent::Kind::focus});
      }
      pending.erase(0, end + 1);
    }
  }
}

void WindowHelper::post(HWND parent, WindowEvent event) {
  const std::lock_guard lock(mutex_);
  if (event.kind == WindowEvent::Kind::focus && !events_.empty() &&
      events_.back().kind == event.kind)
    return;
  events_.push_back(std::move(event));
  ::PostMessageW(parent, kSessionEvent, id_, 0);
}

std::optional<WindowEvent> WindowHelper::next() {
  const std::lock_guard lock(mutex_);
  if (events_.empty()) return std::nullopt;
  auto event = std::move(events_.front());
  events_.pop_front();
  return event;
}

bool WindowHelper::running() const {
  return process_.get() != -1 && ::WaitForSingleObject(handle_of(process_), 0) == WAIT_TIMEOUT;
}

void WindowHelper::request_close() {
  input_ = Fd();
  reader_.request_stop();
}

bool WindowHelper::finished() {
  return reader_.joinable() && ::WaitForSingleObject(reader_.native_handle(), 0) == WAIT_OBJECT_0;
}

bool WindowHelper::wait_for_exit() const {
  const HANDLE handle = handle_of(process_);
  const auto state = ::WaitForSingleObject(handle, 12'000);
  if (state == WAIT_TIMEOUT) {
    ::TerminateProcess(handle, 1);
    ::WaitForSingleObject(handle, 2'000);
  }
  DWORD code = 1;
  return state == WAIT_OBJECT_0 && ::GetExitCodeProcess(handle, &code) && !code;
}

bool WindowHelper::close() {
  if (!reader_.joinable()) return true;
  request_close();
  reader_.join();
  process_ = Fd();
  return clean_;
}

}  // namespace maior::os::win
