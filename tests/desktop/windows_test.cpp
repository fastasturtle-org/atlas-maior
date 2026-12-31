#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "scan/windows_map.h"
#include "scan/windows_recent.h"
#include "support/files.h"
#include "support/temp_dir.h"
#include "util/json_value.h"

namespace maior::os::win {
namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr std::string_view kOrigin = "http://127.0.0.1:41234";
constexpr std::string_view kUrl = "http://127.0.0.1:41234/#token=0123456789abcdef0123456789abcdef";

TEST_CASE("Windows picker offers the profile and ready local drives only") {
  const auto type = [](LPCWSTR root) -> UINT {
    switch (root[0]) {
      case L'C':
        return DRIVE_FIXED;
      case L'D':
        return DRIVE_CDROM;
      case L'X':
        return DRIVE_REMOTE;
      default:
        return DRIVE_REMOVABLE;
    }
  };
  std::vector<std::wstring> probed;
  const auto ready = [&](LPCWSTR root) {
    probed.emplace_back(root);
    return root[0] != L'A';
  };
  constexpr DWORD drives = (1UL << 0) | (1UL << 2) | (1UL << 3) | (1UL << 23) | (1UL << 25);
  const auto places = picker_places(L"C:\\Users\\Test User", drives, type, ready);
  CHECK(places == std::vector<std::wstring>{L"C:\\Users\\Test User", L"C:\\", L"Z:\\"});
  CHECK(probed == std::vector<std::wstring>{L"A:\\", L"C:\\", L"Z:\\"});
  CHECK(picker_places(L"", 1UL << 2, type, ready) == std::vector<std::wstring>{L"C:\\"});
  CHECK(picker_places(L"C:\\Users\\Test User", 0, type, ready) ==
        std::vector<std::wstring>{L"C:\\Users\\Test User"});
}

TEST_CASE("Windows picker and direct launches omit reader options and keep removal permissions") {
  const std::string cli = "C:/Atlas Maior/maior.exe";
  const std::string root = "C:/Test folder";
  CHECK(window_arguments(cli, root, WindowLaunch::command) ==
        std::vector<std::string>{cli, "serve", "--desktop", "--", root});
  CHECK(window_arguments(cli, root, WindowLaunch::picker) ==
        std::vector<std::string>{cli, "serve", "--desktop", "--allow-delete", "--", root});
}

TEST_CASE("Windows desktop accepts only its own loopback origin and the map document") {
  REQUIRE(startup_origin(kUrl) == kOrigin);
  CHECK(page_source(kOrigin, kUrl) == PageSource::local);
  CHECK(page_source(kOrigin, "http://127.0.0.1:41234/#@h-1234567890/") == PageSource::ssh);
  CHECK(page_source(kOrigin, "http://127.0.0.1:41234/?theme=dark#@h-1234567890/demo;2") ==
        PageSource::ssh);
  CHECK(page_source(kOrigin, "http://127.0.0.1:41234/#@invalid") == PageSource::ssh);
  CHECK(page_source(kOrigin, "http://127.0.0.1:41234/?colour=age#/work") == PageSource::local);
  CHECK(page_source(kOrigin, "http://127.0.0.1:41234/#/work#@h-1234567890") == PageSource::local);
  for (const auto* url :
       {"file:///C:/Work", "javascript:void(0)", "about:blank", "https://127.0.0.1:41234/",
        "http://127.0.0.1:41235/", "http://127.0.0.1:41234@other/",
        "http://127.0.0.1:41234/api/v1/status", "http://127.0.0.1:41234//other",
        "http://localhost:41234/", "http://127.0.0.1:41234.example/"}) {
    CHECK_FALSE(page_source(kOrigin, url));
    CHECK_FALSE(startup_origin(url));
  }
  CHECK_FALSE(startup_origin("http://127.0.0.1:0/#token=0123456789abcdef0123456789abcdef"));
  CHECK_FALSE(startup_origin("http://127.0.0.1:65536/#token=0123456789abcdef0123456789abcdef"));
  CHECK_FALSE(startup_origin("http://127.0.0.1:41234/?token=0123456789abcdef0123456789abcdef"));
  CHECK_FALSE(startup_origin("http://127.0.0.1:41234/#token=short"));
  CHECK_FALSE(startup_origin(std::string(kUrl) + "#another"));
}

TEST_CASE("Windows desktop rejects an unrelated root and a credential in a reused event") {
  const std::string ready =
      R"({"event":"ready","tree":"l-1","root_path":"C:/a","url":")" + std::string(kUrl) + R"("})";
  CHECK(startup_event(ready, "C:/a").has_value());
  CHECK_FALSE(startup_event(ready, "C:/b"));
  CHECK_FALSE(startup_event("not JSON", "C:/a"));
  CHECK_FALSE(startup_event(R"({"event":"focus"})", "C:/a"));
  CHECK_FALSE(
      startup_event(R"({"event":"reused","tree":"l-1","root_path":"C:/a","url":"x"})", "C:/a"));
  const auto reused =
      startup_event(R"({"event":"reused","tree":"l-1","root_path":"C:/a"})", "C:/a");
  REQUIRE(reused);
  CHECK(reused->kind == WindowEvent::Kind::reused);
  CHECK(reused->url.empty());
}

TEST_CASE("Windows Home accepts only a user click on an exact current snapshot link") {
  const std::string base = std::string(kOrigin) + "/.maior/places/";
  const std::string prefix = base + "19/";
  HomeSnapshot snapshot{
      19,
      {{L"Home", L"C:\\Home", Place::Icon::home}, {L"Disk", L"E:\\", Place::Icon::drive}},
      {L"C:\\Work\\日記", L"C:\\Work\\\u202Efile"}};
  using Kind = HomeAction::Kind;
  const auto action = [&](const std::string& part) {
    return snapshot.action(kOrigin, prefix + part, true, false);
  };
  REQUIRE(action("browse"));
  CHECK(action("browse")->kind == Kind::browse);
  REQUIRE(action("clear"));
  CHECK(action("clear")->kind == Kind::clear);
  REQUIRE(action("place/0"));
  CHECK(action("place/0")->path == L"C:\\Home");
  REQUIRE(action("place/1"));
  CHECK(action("place/1")->path == L"E:\\");
  REQUIRE(action("recent/1"));
  CHECK(action("recent/1")->path == L"C:\\Work\\\u202Efile");
  CHECK_FALSE(snapshot.action(kOrigin, prefix + "clear", false, false));
  CHECK_FALSE(snapshot.action(kOrigin, prefix + "clear", true, true));
  for (const auto* part : {"",
                           "/",
                           "clear?x",
                           "browse#x",
                           "browse/",
                           "BROWSE",
                           "clear/0",
                           "place/",
                           "place/-1",
                           "place/ 0",
                           "place/2",
                           "place/+0",
                           "place/00",
                           "place/%31",
                           "place/1?",
                           "place/1#",
                           "recent/2",
                           "recent/01",
                           "recent/1/.",
                           "recent/18446744073709551616",
                           "recent/../../C:/Work"})
    CHECK_FALSE(action(part));
  for (const auto* part : {"18/browse", "20/browse", "019/browse", "19//browse", "19/%62rowse",
                           "0/clear", "19/./clear", "19/../19/clear", "+19/clear"})
    CHECK_FALSE(snapshot.action(kOrigin, base + part, true, false));
  for (const auto* origin : {"http://127.0.0.1:4123", "http://localhost:41234",
                             "http://127.0.0.1:41234@other", "https://127.0.0.1:41234", ""})
    CHECK_FALSE(snapshot.action(origin, prefix + "browse", true, false));
  snapshot.state = HomeSnapshot::State::busy;
  CHECK_FALSE(action("clear"));
  CHECK_FALSE(action("recent/0"));
  snapshot.state = HomeSnapshot::State::idle;
  ++snapshot.generation;
  CHECK_FALSE(action("browse"));
}

TEST_CASE("Windows Home emits inert display strings and keeps raw paths native") {
  HomeSnapshot snapshot{42,
                        {{L"Disk \"A\"\\'", L"E:\\", Place::Icon::drive}},
                        {L"D:\\a\u202eb", L"C:\\"},
                        HomeSnapshot::State::clear_error};
  const auto text = snapshot.json();
  const auto parsed = parse_json(text);
  REQUIRE(parsed);
  JsonFields fields(&*parsed);
  CHECK(fields.count("generation") == 42);
  CHECK_FALSE(fields.boolean("busy"));
  CHECK(fields.text("error") == "clear");
  const auto* places = fields.get("places");
  const auto* recent = fields.get("recent");
  REQUIRE(fields.ok());
  REQUIRE(places->array());
  REQUIRE(recent->array());
  REQUIRE(places->array()->size() == 1);
  REQUIRE(recent->array()->size() == 2);
  JsonFields drive(&places->array()->front());
  CHECK(drive.text("name") == "Disk \"A\"\\'");
  CHECK(drive.text("kind") == "drive");
  CHECK(drive.ok());
  JsonFields folder(&recent->array()->front());
  CHECK(folder.text("kind") == "folder");
  CHECK(folder.text("path") == to_utf8(display_place(snapshot.recent.front())));
  CHECK(folder.ok());
  CHECK_FALSE(text.contains("\u202e"));
  CHECK(JsonFields(&recent->array()->back()).text("kind") == "drive");
}

class TestHost {
 public:
  TestHost() {
    if (SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
      initialized_ = true;
      window = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 1280,
                                 800, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    }
  }

  ~TestHost() {
    if (window) ::DestroyWindow(window);
    if (initialized_) ::CoUninitialize();
  }

  bool wait(FunctionRef<bool()> ready, std::chrono::seconds timeout = 20s) {
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < until) {
      MSG message{};
      while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.hwnd == window && message.message == kViewReady) ++navigations;
        if (message.hwnd == window && map &&
            (message.message == WM_TIMER ||
             (message.message >= kSessionEvent && message.message <= kMaySwitch))) {
          if (message.message == kViewReady && fail_next_load) {
            fail_next_load = false;
            message.message = kViewFailed;
          }
          if (message.message == kViewReady && fail_next_scan) {
            // Present the shell with a terminal first status. The real page
            // keeps polling its fixture, so isolate the status element it updates.
            fail_next_scan = false;
            auto* candidate = map->pending_page();
            REQUIRE(candidate);
            REQUIRE(report_failed_scan(candidate));
          }
          if (message.message == hold_message) {
            hold_message = 0;
            delayed_session = message.wParam;
            continue;
          }
          const auto result = map->event(message.message, message.wParam);
          if (result == MapWindow::Result::raise) ++raises;
          if (fail_next_load && message.message == kPlaceChosen)
            REQUIRE(map->event(kOpenPlaces, message.wParam) == MapWindow::Result::handled);
          if (close_during_switch && message.message == kViewReady) {
            close_during_switch = false;
            REQUIRE(map->close());
          }
          if (result != MapWindow::Result::handled && result != MapWindow::Result::raise)
            return false;
          continue;
        }
        if (message.hwnd == window && message.message == kViewFailed) return false;
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
      }
      if (ready()) return true;
      ::MsgWaitForMultipleObjectsEx(0, nullptr, 25, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    return false;
  }

  bool evaluate(ICoreWebView2* page, const wchar_t* code) {
    auto answer = std::make_shared<std::optional<bool>>();
    const auto callback = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
        [answer](HRESULT result, LPCWSTR value) -> HRESULT {
          *answer = SUCCEEDED(result) && value && std::wstring_view(value) == L"true";
          return S_OK;
        });
    if (FAILED(page->ExecuteScript(code, callback.Get()))) return false;
    return wait([&] { return answer->has_value(); }) && **answer;
  }

  bool report_failed_scan(ICoreWebView2* page) {
    return evaluate(page,
                    LR"((() => {
      const current = document.getElementById("app");
      const failure = current.cloneNode(false);
      failure.dataset.homeState = "failed";
      current.replaceWith(failure);
      return true;
    })())");
  }

  // Input is confined to this hidden renderer. The system pointer and keyboard never move.
  void click(ICoreWebView2* page, const wchar_t* selector) {
    REQUIRE_FALSE(::IsWindowVisible(window));
    const auto position = std::make_shared<std::string>();
    const auto callback = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
        [position](HRESULT result, LPCWSTR value) -> HRESULT {
          *position = SUCCEEDED(result) && value ? to_utf8(value) : "null";
          return S_OK;
        });
    const auto script = std::wstring(L"(() => {const a = document.querySelector('") + selector +
                        LR"('); a.scrollIntoView({block:'center', behavior:'instant'});
                        const box = a.getBoundingClientRect();
                        return {x:Math.floor(box.x+box.width/2),y:Math.floor(box.y+box.height/2)};})())";
    REQUIRE(SUCCEEDED(page->ExecuteScript(script.c_str(), callback.Get())));
    REQUIRE(wait([&] { return !position->empty(); }));
    const auto coordinates = parse_json(*position);
    REQUIRE(coordinates);
    JsonFields fields(&*coordinates);
    const auto x = fields.count("x");
    const auto y = fields.count("y");
    REQUIRE(fields.ok());
    for (auto type : {L"mousePressed", L"mouseReleased"}) {
      auto done = std::make_shared<std::optional<bool>>();
      const auto sent = Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
          [done](HRESULT result, LPCWSTR) -> HRESULT {
            *done = SUCCEEDED(result);
            return S_OK;
          });
      const auto params = std::format(
          LR"({{"type":"{}","x":{},"y":{},"button":"left","clickCount":1}})", type, x, y);
      REQUIRE(SUCCEEDED(page->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
                                                         params.c_str(), sent.Get())));
      REQUIRE(wait([&] { return done->has_value(); }));
      REQUIRE(**done);
    }
  }

  HWND window = nullptr;
  MapWindow* map = nullptr;
  bool fail_next_load = false;
  bool fail_next_scan = false;
  bool close_during_switch = false;
  UINT hold_message = 0;
  WPARAM delayed_session = 0;
  unsigned raises = 0;
  unsigned navigations = 0;

 private:
  bool initialized_ = false;
};

std::vector<Place> test_places() {
  test::require_test_home();
  const auto base = fs::canonical(std::getenv("HOME"));
  return {{L"Test Home", (base / "first").native(), Place::Icon::home},
          {L"Test drive", (base / "second").native(), Place::Icon::drive},
          {L"Other map", (base / "third").native(), Place::Icon::folder},
          {L"Unavailable", (base / "gone").native(), Place::Icon::folder}};
}

struct TestPicker {
  std::optional<fs::path> result;
  bool called = false;

  static std::optional<fs::path> pick(HWND window) {
    auto* picker = static_cast<TestPicker*>(::RemovePropW(window, L"Atlas.TestPicker"));
    if (!picker) return std::nullopt;
    picker->called = true;
    return picker->result;
  }
};

void check_marks(const fs::path& root, std::size_t count, bool can_delete) {
  const std::vector<std::string> argv{MAIOR_BINARY,          "set",   "list", "--tree",
                                      root.generic_string(), "--json"};
  const auto answer = os::run_command(argv, Output::discard);
  REQUIRE(answer);
  REQUIRE(answer->status.code == 0);
  const auto json = parse_json(answer->text);
  REQUIRE(json);
  JsonFields fields(&*json);
  CHECK(fields.count("places") == count);
  CHECK(fields.boolean("delete_enabled") == can_delete);
  CHECK(fields.ok());
}

void check_closed(const fs::path& root) {
  const std::vector<std::string> argv{MAIOR_BINARY, "status", "--tree", root.generic_string(),
                                      "--json"};
  const auto result = os::run_command(argv, Output::discard);
  REQUIRE(result);
  CHECK(result->status.code == 3);
}

Fd duplicate(const Fd& file) {
  HANDLE copy = nullptr;
  const auto self = ::GetCurrentProcess();
  REQUIRE(::DuplicateHandle(self, handle_of(file), self, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS));
  return own(copy);
}

TEST_CASE("Windows Home keeps the current map when starting a replacement throws") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::require_test_home();
  const auto base = fs::canonical(h.path());
  const auto first = base / "first";
  const auto second = base / "second";
  const auto data = base / "App";
  for (const auto& folder : {first, second}) test::write_file(folder / "work/item", 1024);
  TestHost host;
  REQUIRE(host.window);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  if (!runtime_available()) SKIP("WebView2 runtime unavailable");

  unsigned attempts = 0;
  std::optional<Child> held;
  Fd process;
  MapWindow map(
      data, test_places, TestPicker::pick,
      [&](std::span<const std::string> argv, wchar_t* env, Fd& child) {
        if (argv.back() != second.generic_string() || ++attempts > 2)
          return start_window_helper(argv, env, child);
        if (attempts == 2) {
          // Fail after creating the helper, keeping it alive until Home responds.
          auto result = start_window_helper(argv, env, child);
          REQUIRE(result);
          held.emplace(std::move(*result));
          process = duplicate(child);
        }
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
      });
  host.map = &map;
  REQUIRE(map.start(host.window, {first, WindowLaunch::command}));
  const auto ready = [&] {
    return map.page() &&
           host.evaluate(map.page(), LR"(!!document.querySelector('#app[data-tree="shown"]'))");
  };
  REQUIRE(host.wait(ready));
  auto* original = map.page();
  REQUIRE(host.evaluate(original,
                        LR"((() => {
    window.errors = 0;
    window.addEventListener('maior:places', ({detail}) => {
      if (!detail.busy && detail.error === 'open') ++window.errors;
    });
    return true;
  })())"));
  host.click(original, LR"(.rail-tab[data-sheet="home"])");
  constexpr auto next = LR"(a[data-place-action="place/1"])";
  REQUIRE(host.wait([&] {
    return host.evaluate(original,
                         LR"(!!document.querySelector('a[data-place-action="place/1"]'))");
  }));
  for (unsigned attempt = 1; attempt <= 2; ++attempt) {
    host.click(original, next);
    const auto reported = std::format(L"window.errors === {}", attempt);
    REQUIRE(host.wait(
        [&] { return map.page() == original && host.evaluate(original, reported.c_str()); }));
    CHECK(attempts == attempt);
    CHECK_FALSE(map.pending_page());
    CHECK(recent_folders(data).empty());
    CHECK(host.navigations == 1);
    check_marks(first, 0, false);
  }
  REQUIRE(map.draining());
  REQUIRE(process.get() != -1);
  CHECK(::WaitForSingleObject(handle_of(process), 0) == WAIT_TIMEOUT);
  REQUIRE(held);
  held->input = Fd();
  REQUIRE(host.wait([&] { return !map.draining(); }));
  CHECK(::WaitForSingleObject(handle_of(process), 0) == WAIT_OBJECT_0);
  held.reset();
  check_closed(second);
  host.click(original, next);
  REQUIRE(host.wait([&] { return map.page() != original && ready(); }));
  CHECK(attempts == 3);
  CHECK_FALSE(::IsWindowVisible(host.window));
  CHECK(map.close());
  check_closed(first);
  check_closed(second);
}

TEST_CASE("Windows titles follow SSH and local reloads in the same hidden map window") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::require_test_home();
  const auto base = fs::canonical(h.path());
  const auto first = base / "first";
  test::write_file(first / "item", 1024);
  TestHost host;
  REQUIRE(host.window);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  if (!runtime_available()) SKIP("WebView2 runtime unavailable");
  MapWindow map(base / "App", test_places, TestPicker::pick);
  host.map = &map;
  REQUIRE(map.start(host.window, {first, WindowLaunch::command}));
  const auto title = [&] {
    std::wstring text(::GetWindowTextLengthW(host.window) + 1, L'\0');
    text.resize(::GetWindowTextW(host.window, text.data(), static_cast<int>(text.size())));
    return text;
  };
  const auto local = L"Atlas Maior — " + display_place(first.native());
  REQUIRE(host.wait([&] { return map.page() && title() == local; }));
  auto* page = map.page();
  // The fake address names no open connection. It never asks the broker to open one.
  REQUIRE(host.evaluate(
      page, LR"(history.pushState(null, "", "/?theme=dark#@h-0123456789/private;2"); true)"));
  REQUIRE(SUCCEEDED(page->Reload()));
  REQUIRE(host.wait([&] { return title() == L"Atlas Maior — SSH"; }));
  REQUIRE(host.evaluate(page, LR"(document.title = "misleading document title"; true)"));
  CHECK(title() == L"Atlas Maior — SSH");
  REQUIRE(host.evaluate(page, LR"(history.pushState(null, "", "/"); true)"));
  REQUIRE(SUCCEEDED(page->Reload()));
  REQUIRE(host.wait([&] { return title() == local; }));
  CHECK(map.page() == page);
  CHECK_FALSE(::IsWindowVisible(host.window));
  CHECK(map.close());
  check_closed(first);
}

TEST_CASE("Windows opening keeps the first WebView hidden until its page is loaded") {
  const bool close_during_startup = GENERATE(false, true);
  CAPTURE(close_during_startup);
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::require_test_home();
  const auto base = fs::canonical(h.path());
  const auto first = base / "first";
  test::write_file(first / "item", 1024);
  TestHost host;
  REQUIRE(host.window);
  if (!runtime_available()) SKIP("WebView2 runtime unavailable");
  MapWindow map(base / "App", test_places, TestPicker::pick);
  host.map = &map;
  // The host itself is never shown. Inspect the child's own visibility bit.
  const auto visible_child = [&] {
    for (auto child = ::GetWindow(host.window, GW_CHILD); child;
         child = ::GetWindow(child, GW_HWNDNEXT)) {
      if (::GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) return true;
    }
    return false;
  };
  host.hold_message = kSessionEvent;
  REQUIRE(map.start(host.window, {first, WindowLaunch::picker}));
  REQUIRE(host.wait([&] { return host.delayed_session && host.raises == 1; }));
  CHECK(map.opening_folder() == first.native());
  CHECK_FALSE(map.pending_page());
  const auto session = host.delayed_session;
  host.hold_message = kViewReady;
  REQUIRE(map.event(kSessionEvent, session) == MapWindow::Result::handled);
  REQUIRE(host.wait([&] { return !host.hold_message; }));
  REQUIRE(map.pending_page());
  CHECK_FALSE(map.page());
  CHECK(map.opening_folder() == first.native());
  map.resize();
  CHECK_FALSE(visible_child());
  CHECK(host.raises == 1);
  if (!close_during_startup) {
    // The initial page must also be shown on a failed scan so it can offer recovery.
    REQUIRE(host.report_failed_scan(map.pending_page()));
    REQUIRE(map.event(kViewReady, session) == MapWindow::Result::handled);
    CHECK(map.opening_folder().empty());
    CHECK(map.page());
    CHECK(visible_child());
  }
  CHECK_FALSE(::IsWindowVisible(host.window));
  CHECK(map.close());
  CHECK(map.opening_folder().empty());
  check_closed(first);
}

TEST_CASE("Windows Home stays responsive while the old helper stops") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::require_test_home();
  const auto base = fs::canonical(h.path());
  const auto first = base / "first";
  const auto second = base / "second";
  for (const auto& folder : {first, second}) test::write_file(folder / "work/item", 1024);
  TestHost host;
  REQUIRE(host.window);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  if (!runtime_available()) SKIP("WebView2 runtime unavailable");

  const bool reject = GENERATE(false, true);
  CAPTURE(reject);
  const auto slow = (reject ? second : first).generic_string();
  Fd writer, process;
  MapWindow map(base / "App", test_places, TestPicker::pick,
                [&](std::span<const std::string> argv, wchar_t* env, Fd& child) {
                  auto result = start_window_helper(argv, env, child);
                  if (result && argv.back() == slow) {
                    writer = duplicate(result->input);
                    process = duplicate(child);
                  }
                  return result;
                });
  host.map = &map;
  REQUIRE(map.start(host.window, {first, WindowLaunch::command}));
  const auto ready = [&] {
    return map.page() &&
           host.evaluate(map.page(), LR"(!!document.querySelector('#app[data-tree="shown"]'))");
  };
  REQUIRE(host.wait(ready));
  const auto original = map.page();
  host.click(original, LR"(.rail-tab[data-sheet="home"])");
  REQUIRE(host.wait(
      [&] { return host.evaluate(original, L"!!document.querySelector('[data-place-action]')"); }));

  // Keep the real helper alive via an extra pipe writer. Release the writer only
  // after the active renderer has responded, with a fallback for a broken handover.
  std::jthread delay;
  const auto hold = [&] {
    REQUIRE(writer.get() != -1);
    delay = std::jthread([copy = std::move(writer)](std::stop_token stop) mutable {
      std::mutex mutex;
      std::unique_lock lock(mutex);
      std::condition_variable_any wake;
      wake.wait_for(lock, stop, 8s, [] { return false; });
      copy = Fd();
    });
  };
  if (!reject) hold();
  host.fail_next_load = reject;
  host.click(original, LR"(a[data-place-action="place/1"])");
  if (reject) {
    REQUIRE(host.wait([&] { return writer.get() != -1; }));
    hold();
    REQUIRE(host.wait([&] {
      return !host.fail_next_load &&
             host.evaluate(
                 original,
                 L"document.querySelector('.home-message').classList.contains('is-error')");
    }));
    CHECK(map.page() == original);
    host.click(map.page(), L"#home-current");
    REQUIRE(host.wait(
        [&] { return host.evaluate(original, L"document.querySelector('#home-page').hidden"); }));
  } else {
    REQUIRE(host.wait([&] { return map.page() != original && ready(); }));
  }
  REQUIRE(map.draining());
  REQUIRE(::PostMessageW(host.window, kOpenPlaces, reject ? 1 : 2, 0));
  REQUIRE(host.wait([&] {
    return host.evaluate(map.page(), L"document.querySelector('#app').dataset.homeOpen === 'true'");
  }));
  CHECK(::WaitForSingleObject(handle_of(process), 0) == WAIT_TIMEOUT);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  delay.request_stop();
  REQUIRE(host.wait([&] { return !map.draining(); }));
  CHECK(::WaitForSingleObject(handle_of(process), 0) == WAIT_OBJECT_0);
  CHECK(map.close());
  check_closed(first);
  check_closed(second);
}

TEST_CASE("Windows Home switches roots in one hidden window and restores each review list") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  test::require_test_home();
  const auto base = fs::canonical(h.path());
  const auto data = base / "App";
  const auto first = base / "first";
  const auto second = base / "second";
  const auto third = base / "third";
  for (const auto& folder : {first, second, third}) test::write_file(folder / "work/item", 1024);
  TestHost host;
  REQUIRE(host.window);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  if (!runtime_available()) SKIP("WebView2 runtime unavailable");
  MapWindow map(data, test_places, TestPicker::pick);
  host.map = &map;
  REQUIRE(map.start(host.window, {first, WindowLaunch::command}));
  const auto ready = [&] {
    return map.page() &&
           host.evaluate(
               map.page(),
               LR"(!!document.querySelector('#app[data-tree="shown"][data-home-state="ready"]'))");
  };
  REQUIRE(host.wait(ready));
  REQUIRE(recent_folders(data).empty());
  const std::vector<std::string> add{
      MAIOR_BINARY,           "set",    "add", "--tree",
      first.generic_string(), "--json", "--",  (first / "work").generic_string()};
  const auto marked = os::run_command(add, Output::discard);
  REQUIRE(marked);
  REQUIRE(marked->status.code == 0);
  check_marks(first, 1, false);

  const auto on_home = [&] {
    return host.evaluate(
        map.page(),
        LR"(!!document.querySelector('#app[data-home-open="true"][data-switch-safe="true"] a[data-place-action="browse"]'))");
  };
  auto* original = map.page();
  REQUIRE(host.evaluate(original,
                        LR"((() => {
    window.homeRequests = 0;
    window.addEventListener('maior:home', () => ++window.homeRequests);
    window.escapeHome = () => document.dispatchEvent(new KeyboardEvent('keydown', {
      key: 'Escape', code: 'Escape', bubbles: true, cancelable: true
    }));
    window.addEventListener('maior:places', e => {
      window.snapshot = e.detail;
      if (e.detail.busy) {
        window.escapeHome();
        window.blocked = document.querySelector('#app').dataset.homeOpen === 'true'
          && document.querySelector('#home-current').disabled;
      }
    });
    window.firstLoad = performance.timeOrigin;
    return true;
  })())"));
  REQUIRE(::PostMessageW(host.window, kOpenPlaces, 1, 0));
  REQUIRE(host.wait(on_home));
  REQUIRE(host.evaluate(original,
                        LR"((() => {
    window.escapeHome();
    return document.querySelector('#app').dataset.homeOpen === 'false'
      && performance.timeOrigin === window.firstLoad;
  })())"));
  REQUIRE(::PostMessageW(host.window, kOpenPlaces, 1, 0));
  REQUIRE(host.wait(on_home));
  const auto choose = [&](const wchar_t* name) {
    const auto selector = std::format(LR"(a[data-place-action="{}"])", name);
    host.click(map.page(), selector.c_str());
  };
  const auto browse = [&](std::optional<fs::path> folder) {
    TestPicker picker{std::move(folder)};
    REQUIRE(::SetPropW(host.window, L"Atlas.TestPicker", &picker));
    choose(L"browse");
    REQUIRE(host.wait([&] { return picker.called; }));
  };
  browse(std::nullopt);
  REQUIRE(host.wait([&] { return host.evaluate(original, L"!snapshot.busy && !snapshot.error"); }));
  CHECK(host.navigations == 1);
  choose(L"place/3");
  REQUIRE(host.wait(
      [&] { return host.evaluate(original, L"snapshot.error === 'open' && !snapshot.busy"); }));
  REQUIRE(map.page() == original);
  CHECK(recent_folders(data).empty());
  choose(L"place/0");
  REQUIRE(host.wait([&] {
    return host.evaluate(original, L"document.querySelector('#app').dataset.homeOpen !== 'true'");
  }));
  CHECK(host.navigations == 1);
  check_marks(first, 1, false);
  host.click(original, LR"(.rail-tab[data-sheet="home"])");
  REQUIRE(host.wait(on_home));

  WindowHelper other(100);
  std::optional<WindowEvent> event;
  {
    WindowHelper duplicate(101);
    REQUIRE(duplicate.start(host.window, first.generic_string(), WindowLaunch::picker));
    REQUIRE(host.wait([&] { return (event = duplicate.next()).has_value(); }));
    REQUIRE(event->kind == WindowEvent::Kind::reused);
    CHECK(duplicate.close());
    REQUIRE(host.wait([&] {
      return host.evaluate(original,
                           L"document.querySelector('#app').dataset.homeOpen === 'false'");
    }));
    CHECK(host.navigations == 1);
    check_marks(first, 1, false);
    host.click(original, LR"(.rail-tab[data-sheet="home"])");
    REQUIRE(host.wait(on_home));
  }
  REQUIRE(other.start(host.window, third.generic_string(), WindowLaunch::command));
  REQUIRE(host.wait([&] { return (event = other.next()).has_value(); }));
  REQUIRE(event->kind == WindowEvent::Kind::ready);
  choose(L"place/2");
  REQUIRE(host.wait([&] { return (event = other.next()).has_value(); }));
  CHECK(event->kind == WindowEvent::Kind::focus);
  REQUIRE(host.wait(
      [&] { return host.evaluate(original, L"!snapshot.busy && snapshot.recent.length === 2"); }));
  CHECK(map.page() == original);
  check_marks(third, 0, false);
  CHECK(other.close());

  host.fail_next_load = true;
  choose(L"place/1");
  REQUIRE(host.wait([&] {
    return !host.fail_next_load &&
           host.evaluate(original, L"snapshot.error === 'open' && !snapshot.busy");
  }));
  REQUIRE(map.page() == original);
  CHECK(host.evaluate(
      original, L"performance.timeOrigin === window.firstLoad && blocked && homeRequests === 2"));
  REQUIRE(host.wait([&] { return !map.draining(); }));
  check_closed(second);
  check_marks(first, 1, false);
  host.fail_next_scan = true;
  const auto before_failure = host.navigations;
  REQUIRE(host.evaluate(original, L"window.previousSnapshot = snapshot.generation; true"));
  choose(L"place/1");
  REQUIRE(host.wait(
      [&] {
        return !host.fail_next_scan && host.navigations > before_failure && !map.pending_page() &&
               map.page() == original &&
               host.evaluate(original,
                             L"snapshot.generation > previousSnapshot && "
                             L"snapshot.error === 'open' && !snapshot.busy && "
                             L"performance.timeOrigin === window.firstLoad");
      },
      5s));
  REQUIRE(host.wait([&] { return !map.draining(); }));
  check_closed(second);
  check_marks(first, 1, false);

  // Both renderers are ready. Delay the final permission to swap until after a
  // real CLI request has asked the window to show the original root again.
  host.hold_message = kMaySwitch;
  choose(L"place/1");
  REQUIRE(host.wait([&] { return host.delayed_session != 0; }));
  REQUIRE(map.pending_page());
  CHECK(map.opening_folder().empty());
  const std::vector<std::string> reopen{MAIOR_BINARY, "open", first.generic_string(), "--wait",
                                        "--json"};
  const auto reply = os::run_command(reopen, Output::discard);
  REQUIRE(reply);
  REQUIRE(reply->status.code == 0);
  REQUIRE(host.wait(
      [&] {
        return !map.pending_page() && map.page() == original &&
               host.evaluate(original,
                             L"!snapshot.busy && !snapshot.error && "
                             L"document.querySelector('#home-page').hidden");
      },
      5s));
  CHECK(map.event(kMaySwitch, host.delayed_session) == MapWindow::Result::handled);
  CHECK(map.page() == original);
  REQUIRE(host.wait([&] { return !map.draining(); }));
  check_closed(second);
  check_marks(first, 1, false);
  host.click(original, LR"(.rail-tab[data-sheet="home"])");
  REQUIRE(host.wait(on_home));
  browse(second);
  REQUIRE(host.wait([&] { return map.page() != original && ready(); }));
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  REQUIRE(host.wait([&] { return !map.draining(); }));
  check_closed(first);
  check_marks(second, 0, true);
  auto* replacement = map.page();
  host.click(replacement, LR"(.rail-tab[data-sheet="home"])");
  REQUIRE(host.wait(on_home));
  const auto paths = recent_folders(data);
  const auto found = std::ranges::find(paths, first.native());
  REQUIRE(found != paths.end());
  choose(std::format(L"recent/{}", found - paths.begin()).c_str());
  REQUIRE(host.wait([&] { return map.page() != replacement && ready(); }));
  REQUIRE(host.wait([&] { return !map.draining(); }));
  check_closed(second);
  check_marks(first, 1, true);
  host.click(map.page(), LR"(.rail-tab[data-sheet="home"])");
  REQUIRE(host.wait(on_home));
  choose(L"clear");
  REQUIRE(host.wait([&] { return recent_folders(data).empty(); }));
  check_marks(first, 1, true);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  host.close_during_switch = true;
  choose(L"place/1");
  REQUIRE(host.wait([&] { return !host.close_during_switch; }));
  CHECK_FALSE(map.page());
  check_closed(first);
  check_closed(second);
  CHECK(fs::file_size(first / "work/item") == 1024);
}

TEST_CASE("Windows Home cancels lookalike and scripted links in a hidden WebView2 page") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const test::TempDir tree;
  test::require_test_home();
  const auto root = fs::canonical(tree.path()).generic_string();
  TestHost host;
  REQUIRE(host.window);
  if (!runtime_available()) SKIP("WebView2 runtime unavailable");
  WindowHelper server;
  REQUIRE(server.start(host.window, root, WindowLaunch::command));
  std::optional<WindowEvent> event;
  REQUIRE(host.wait([&] { return (event = server.next()).has_value(); }));
  REQUIRE(event->kind == WindowEvent::Kind::ready);
  auto map = std::make_shared<MapView>(host.window);
  REQUIRE(map->start(h.path() / "data", event->url));
  REQUIRE(host.wait([&] { return host.navigations == 1; }));
  auto* page = map->page();
  REQUIRE(host.wait([&] {
    return host.evaluate(
        page, LR"(!!document.querySelector('#app[data-tree="shown"][data-home-state="ready"]'))");
  }));
  map->home();
  REQUIRE(host.evaluate(page,
                        LR"((() => {
    window.addEventListener("maior:places", e => window.testSnapshot = e.detail);
    const root = document.querySelector('#app');
    if (root.dataset.homeOpen !== 'true' || root.dataset.switchSafe !== 'true') return false;
    const a = document.createElement('a');
    a.id = 'test-link';
    a.dataset.placeAction = 'browse';
    a.href = '/.maior/places/5/browse';
    a.textContent = 'Browse';
    a.style.cssText = 'position:fixed;left:40px;top:40px;z-index:2147483647';
    document.body.append(a);
    return true;
  })())"));
  map->publish({5, {{L"Test \"});window.executed=true;//", tree.path().native()}}});
  REQUIRE(host.evaluate(page, LR"(window.testSnapshot.generation === 5 && !window.executed)"));
  const auto set_link = [&](const wchar_t* path) {
    const auto script =
        std::wstring(
            L"(() => {const a=document.getElementById('test-link'); a.setAttribute('href','") +
        path + L"'); a.dataset.placeAction=a.href.split('/').pop(); return true})()";
    REQUIRE(host.evaluate(page, script.c_str()));
  };
  REQUIRE(host.evaluate(page, L"document.getElementById('test-link').click();true"));
  set_link(L"/.maior/places/5/../5/browse");
  host.click(page, L"#test-link");
  set_link(L"/.maior/places/4/browse");
  host.click(page, L"#test-link");
  set_link(L"/.maior/places/5/clear");
  map->resume();
  host.click(page, L"#test-link");
  REQUIRE(host.evaluate(page, L"document.querySelector('#app').dataset.switchSafe === 'false'"));
  map->check_switch(7);
  std::optional<MapView::Check> safe;
  REQUIRE(host.wait([&] { return (safe = map->take_check(7)).has_value(); }));
  CHECK(*safe == MapView::Check::failed);
  CHECK_FALSE(map->take_check(7));
  set_link(L"/.maior/places/5/browse");
  map->home();
  REQUIRE(host.evaluate(page, L"document.querySelector('#app').dataset.switchSafe === 'true'"));
  map->check_switch(8);
  REQUIRE(host.wait([&] { return (safe = map->take_check(8)).has_value(); }));
  CHECK(*safe == MapView::Check::ready);
  CHECK_FALSE(map->take_action());
  host.click(page, L"#test-link");
  std::optional<HomeAction> command;
  REQUIRE(host.wait([&] { return (command = map->take_action()).has_value(); }));
  CHECK(command->kind == HomeAction::Kind::browse);
  CHECK(host.navigations == 1);
  CHECK(host.evaluate(page, L"location.pathname === '/' && window.testSnapshot.generation === 5"));
  map->close();
  CHECK(server.close());
}

TEST_CASE("Windows desktop starts a hidden private WebView2 map and stops only its own helper") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const test::TempDir tree;
  test::require_test_home();
  test::write_file(tree.path() / "a folder/test.bin", 65536);
  test::write_file(tree.path() / "another folder/file.bin", 16384);
  const auto root = fs::canonical(tree.path()).generic_string();
  TestHost host;
  REQUIRE(host.window);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  if (!runtime_available())
    SKIP("Install the Evergreen WebView2 Runtime for the hidden browser check");
  WindowHelper server;
  REQUIRE(server.start(host.window, root, WindowLaunch::command));
  std::optional<WindowEvent> event;
  REQUIRE(host.wait([&] { return (event = server.next()).has_value(); }));
  REQUIRE(event->kind == WindowEvent::Kind::ready);
  auto map = std::make_shared<MapView>(host.window);
  REQUIRE(map->start(h.path() / "temporary web data", event->url));
  REQUIRE(host.wait([&] { return host.navigations == 1; }));
  REQUIRE(map->page());
  ComPtr<ICoreWebView2_13> current;
  ComPtr<ICoreWebView2Profile> profile;
  REQUIRE(SUCCEEDED(map->page()->QueryInterface(IID_PPV_ARGS(&current))));
  REQUIRE(SUCCEEDED(current->get_Profile(&profile)));
  BOOL private_mode = FALSE;
  REQUIRE(SUCCEEDED(profile->get_IsInPrivateModeEnabled(&private_mode)));
  CHECK(private_mode);
  profile.Reset();
  current.Reset();
  ComPtr<ICoreWebView2Settings> settings;
  REQUIRE(SUCCEEDED(map->page()->get_Settings(&settings)));
  BOOL enabled = TRUE;
  REQUIRE(SUCCEEDED(settings->get_IsWebMessageEnabled(&enabled)));
  CHECK_FALSE(enabled);
  REQUIRE(SUCCEEDED(settings->get_AreHostObjectsAllowed(&enabled)));
  CHECK_FALSE(enabled);
  REQUIRE(SUCCEEDED(settings->get_AreDevToolsEnabled(&enabled)));
  CHECK_FALSE(enabled);
  settings.Reset();
  const auto* ready =
      LR"(document.readyState === 'complete' && !location.href.includes("token=") &&
    document.querySelector("#screen")?.hidden === true && document.querySelector(".map-surface") !== null)";
  REQUIRE(host.wait([&] { return host.evaluate(map->page(), ready); }));
  // Some runtime builds leave postMessage callable even when disabled. Check
  // delivery, not the presence of the function or the return code of the send.
  auto received = std::make_shared<bool>(false);
  const auto handler = Callback<ICoreWebView2WebMessageReceivedEventHandler>(
      [received](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*) -> HRESULT {
        *received = true;
        return S_OK;
      });
  EventRegistrationToken subscription{};
  REQUIRE(SUCCEEDED(map->page()->add_WebMessageReceived(handler.Get(), &subscription)));
  REQUIRE(host.evaluate(map->page(),
                        LR"((() => {
    window.testMessageSeen = false;
    try { window.chrome.webview.addEventListener("message", () => { window.testMessageSeen = true; }); } catch {}
    try { window.chrome.webview.postMessage("probe"); } catch {}
    return true;
  })())"));
  (void)map->page()->PostWebMessageAsString(L"probe");
  CHECK(host.evaluate(map->page(),
                      LR"((() => {
    document.dispatchEvent(new KeyboardEvent("keydown", {key: "k", code: "KeyK", ctrlKey: true, bubbles: true}));
    return !document.querySelector("#commands-root").hidden;
  })())"));
  CHECK(host.evaluate(map->page(),
                      LR"((() => {
    document.dispatchEvent(new KeyboardEvent("keydown", {key: "Escape", code: "Escape", bubbles: true}));
    return document.querySelector("#commands-root").hidden;
  })())"));
  const std::vector<std::string> argv{MAIOR_BINARY, "open", root, "--wait", "--json"};
  const auto reopened = os::run_command(argv, Output::discard);
  REQUIRE(reopened);
  REQUIRE(reopened->status.code == 0);
  const auto local = parse_json(reopened->text);
  REQUIRE(local);
  JsonFields fields(&*local);
  CHECK_FALSE(fields.boolean("delete_enabled"));
  CHECK(fields.boolean("review_enabled"));
  CHECK(fields.text("root_path") == root);
  CHECK(fields.ok());
  REQUIRE(host.wait([&] { return (event = server.next()).has_value(); }));
  CHECK(event->kind == WindowEvent::Kind::focus);
  CHECK(host.navigations == 1);
  CHECK_FALSE(*received);
  CHECK(host.evaluate(map->page(), L"window.testMessageSeen === false"));
  REQUIRE(SUCCEEDED(map->page()->remove_WebMessageReceived(subscription)));
  const std::vector<std::string> add{MAIOR_BINARY,        "set",    "add", "--tree",
                                     fields.text("tree"), "--json", "--",  root + "/a folder"};
  const auto marked = os::run_command(add, Output::discard);
  REQUIRE(marked);
  REQUIRE(marked->status.code == 0);
  REQUIRE(host.evaluate(map->page(), L"window.dispatchEvent(new Event('focus'))"));
  CHECK(host.wait([&] {
    return host.evaluate(
        map->page(),
        LR"(document.querySelector('.rail-tab[data-sheet="set"]').title.includes("1 item"))");
  }));
  REQUIRE(host.evaluate(
      map->page(),
      LR"((() => {document.querySelector('.rail-tab[data-sheet="set"]').click(); return true;})())"));
  CHECK(host.wait([&] {
    return host.evaluate(map->page(), LR"(document.body.innerText.includes("Review only."))");
  }));
  CHECK(host.navigations == 1);
  REQUIRE(host.evaluate(
      map->page(),
      LR"((() => {document.querySelector('.rail-tab[data-sheet="disk"]').click(); return true;})())"));
  REQUIRE(::SetWindowPos(host.window, nullptr, 0, 0, 960, 680, SWP_NOZORDER | SWP_NOACTIVATE));
  map->resize();
  CHECK(host.evaluate(map->page(), L"innerWidth > 100 && innerWidth <= 960"));
  CHECK_FALSE(::IsWindowVisible(host.window));
  REQUIRE(SUCCEEDED(map->page()->Reload()));
  REQUIRE(host.wait([&] { return host.navigations >= 2; }));
  CHECK(host.wait([&] { return host.evaluate(map->page(), ready); }));
  UINT pid = 0;
  REQUIRE(SUCCEEDED(map->page()->get_BrowserProcessId(&pid)));
  const Fd browser = own(::OpenProcess(SYNCHRONIZE, FALSE, pid));
  map->close();
  CHECK(server.close());
  if (browser.get() > 0)
    CHECK(host.wait([&] { return ::WaitForSingleObject(handle_of(browser), 0) == WAIT_OBJECT_0; }));
  const std::vector<std::string> status{MAIOR_BINARY, "status", "--json"};
  const auto after = os::run_command(status, Output::discard);
  REQUIRE(after);
  CHECK(after->status.code == 3);
}

TEST_CASE("Windows desktop reopens a temporary map without changing the owner's permissions") {
  const test::TempDir h;
  const test::TempHome home(h.path());
  const test::TempDir tree;
  test::require_test_home();
  const auto root = fs::canonical(tree.path()).generic_string();
  TestHost host;
  REQUIRE(host.window);
  REQUIRE_FALSE(::IsWindowVisible(host.window));
  for (const auto launch : {WindowLaunch::command, WindowLaunch::picker}) {
    const bool allow = launch == WindowLaunch::picker;
    WindowHelper first;
    REQUIRE(first.start(host.window, root, launch));
    std::optional<WindowEvent> event;
    REQUIRE(host.wait([&] { return (event = first.next()).has_value(); }));
    REQUIRE(event->kind == WindowEvent::Kind::ready);
    WindowHelper duplicate;
    REQUIRE(
        duplicate.start(host.window, root, allow ? WindowLaunch::command : WindowLaunch::picker));
    REQUIRE(host.wait([&] { return (event = duplicate.next()).has_value(); }));
    REQUIRE(event->kind == WindowEvent::Kind::reused);
    CHECK(event->url.empty());
    CHECK(duplicate.close());
    REQUIRE(host.wait([&] { return (event = first.next()).has_value(); }));
    CHECK(event->kind == WindowEvent::Kind::focus);
    const std::vector<std::string> argv{MAIOR_BINARY, "open",   "--no-open",
                                        "--wait",     "--json", root};
    const auto response = os::run_command(argv, Output::discard);
    REQUIRE(response);
    REQUIRE(response->status.code == 0);
    const auto data = parse_json(response->text);
    REQUIRE(data);
    JsonFields fields(&*data);
    CHECK(fields.boolean("delete_enabled") == allow);
    CHECK(fields.boolean("review_enabled"));
    CHECK(fields.ok());
    CHECK(first.close());
  }
}

}  // namespace
}  // namespace maior::os::win
