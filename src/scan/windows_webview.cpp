#include "scan/windows_webview.h"

#include <utility>

#include "scan/windows_places_paint.h"
#include "util/json.h"

namespace maior::os::win {
namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kMayLeave[] =
    LR"(!!document.querySelector('#app[data-home-open="true"][data-switch-safe="true"]'))";

// Keep the literal href from the user's click. A browser normalizes dot segments
// before reporting a navigation, and scripts can also cause a navigation.
constexpr wchar_t kWatchClicks[] =
    LR"((() => {
  let clicked = '';
  Object.defineProperty(document, 'maiorPlaceClick', {
    get() { const href = clicked; clicked = ''; return href; }
  });
  window.addEventListener('click', e => {
    const link = e.target.closest?.('a[data-place-action]');
    clicked = '';
    if (!link || e.defaultPrevented || !e.isTrusted || e.button !== 0 ||
        e.ctrlKey || e.altKey || e.metaKey || e.shiftKey) return;
    const raw = link.getAttribute('href');
    if (raw?.endsWith('/' + link.dataset.placeAction)) clicked = raw;
  });
})())";

struct ComText {
  LPWSTR value = nullptr;
  ~ComText() { ::CoTaskMemFree(value); }
};

bool restrict_view(ICoreWebView2* view) {
  ComPtr<ICoreWebView2Settings> base;
  ComPtr<ICoreWebView2Settings4> settings;
  if (FAILED(view->get_Settings(&base)) || FAILED(base.As(&settings))) return false;
  return SUCCEEDED(settings->put_AreHostObjectsAllowed(FALSE)) &&
         SUCCEEDED(settings->put_IsWebMessageEnabled(FALSE)) &&
         SUCCEEDED(settings->put_AreDevToolsEnabled(FALSE)) &&
         SUCCEEDED(settings->put_AreDefaultContextMenusEnabled(FALSE)) &&
         SUCCEEDED(settings->put_AreDefaultScriptDialogsEnabled(FALSE)) &&
         SUCCEEDED(settings->put_IsStatusBarEnabled(FALSE)) &&
         SUCCEEDED(settings->put_AreBrowserAcceleratorKeysEnabled(FALSE)) &&
         SUCCEEDED(settings->put_IsGeneralAutofillEnabled(FALSE)) &&
         SUCCEEDED(settings->put_IsPasswordAutosaveEnabled(FALSE));
}

bool restrict_navigation(ICoreWebView2* view, const std::string& origin,
                         ICoreWebView2Environment* environment) {
  EventRegistrationToken token{};
  const auto frame = Callback<ICoreWebView2NavigationStartingEventHandler>(
      [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
        return args->put_Cancel(TRUE);
      });
  const auto popup = Callback<ICoreWebView2NewWindowRequestedEventHandler>(
      [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
        return args->put_Handled(TRUE);
      });
  const auto permission = Callback<ICoreWebView2PermissionRequestedEventHandler>(
      [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
        return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
      });
  const auto download = Callback<ICoreWebView2DownloadStartingEventHandler>(
      [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
        return args->put_Cancel(TRUE);
      });
  const auto external = Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
      [](ICoreWebView2*, ICoreWebView2LaunchingExternalUriSchemeEventArgs* args) -> HRESULT {
        return args->put_Cancel(TRUE);
      });
  ComPtr<ICoreWebView2WebResourceResponse> blocked;
  if (FAILED(environment->CreateWebResourceResponse(nullptr, 403, L"Forbidden",
                                                    L"Content-Type: text/plain", &blocked)))
    return false;
  const auto resource = Callback<ICoreWebView2WebResourceRequestedEventHandler>(
      [blocked, prefix = to_wide(origin) + L'/'](
          ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        ComText uri;
        if (SUCCEEDED(args->get_Request(&request)) && request &&
            SUCCEEDED(request->get_Uri(&uri.value)) && uri.value) {
          const std::wstring_view url(uri.value);
          if (url.starts_with(prefix) || url.starts_with(L"data:image/")) return S_OK;
        }
        return args->put_Response(blocked.Get());
      });
  ComPtr<ICoreWebView2_18> modern;
  return SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&modern))) &&
         SUCCEEDED(view->add_FrameNavigationStarting(frame.Get(), &token)) &&
         SUCCEEDED(view->add_NewWindowRequested(popup.Get(), &token)) &&
         SUCCEEDED(view->add_PermissionRequested(permission.Get(), &token)) &&
         SUCCEEDED(modern->add_DownloadStarting(download.Get(), &token)) &&
         SUCCEEDED(modern->add_LaunchingExternalUriScheme(external.Get(), &token)) &&
         SUCCEEDED(
             view->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)) &&
         SUCCEEDED(view->add_WebResourceRequested(resource.Get(), &token));
}

}  // namespace

bool runtime_available() {
  ComText version;
  return SUCCEEDED(::GetAvailableCoreWebView2BrowserVersionString(nullptr, &version.value)) &&
         version.value && *version.value;
}

bool MapView::start(const std::filesystem::path& data, std::string url) {
  const auto origin = startup_origin(url);
  if (!origin || !window_ || !data.is_absolute()) return false;
  origin_ = *origin;
  startup_url_ = to_wide(url);
  const auto created = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
      [weak = weak_from_this()](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
        const auto self = weak.lock();
        if (!self || !self->window_) return S_OK;
        if (FAILED(result) || !environment || !self->create_controller(environment)) self->fail();
        return S_OK;
      });
  return SUCCEEDED(
      ::CreateCoreWebView2EnvironmentWithOptions(nullptr, data.c_str(), nullptr, created.Get()));
}

bool MapView::create_controller(ICoreWebView2Environment* environment) {
  ComPtr<ICoreWebView2ControllerOptions> options;
  if (FAILED(environment->QueryInterface(IID_PPV_ARGS(&environment_))) ||
      FAILED(environment_->CreateCoreWebView2ControllerOptions(&options)) ||
      FAILED(options->put_IsInPrivateModeEnabled(TRUE)))
    return false;
  // Set the colour before the controller exists, including its initial blank document.
  ComPtr<ICoreWebView2ControllerOptions3> colours;
  if (SUCCEEDED(options.As(&colours))) {
    const COLORREF paper = window_paper(dark_appearance());
    colours->put_DefaultBackgroundColor(
        {255, GetRValue(paper), GetGValue(paper), GetBValue(paper)});
  }
  const auto created = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
      [weak = weak_from_this()](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
        const auto self = weak.lock();
        if (!self || !self->window_) return S_OK;
        if (FAILED(result) || !controller || !self->configure(controller)) self->fail();
        return S_OK;
      });
  return SUCCEEDED(
      environment_->CreateCoreWebView2ControllerWithOptions(window_, options.Get(), created.Get()));
}

bool MapView::configure(ICoreWebView2Controller* controller) {
  controller_ = controller;
  if (!visible_ && FAILED(controller_->put_IsVisible(FALSE))) return false;
  if (FAILED(controller_->get_CoreWebView2(&view_)) || !view_ || !restrict_view(view_.Get()) ||
      !restrict_navigation(view_.Get(), origin_, environment_.Get()))
    return false;
  EventRegistrationToken token{};
  const auto main = Callback<ICoreWebView2NavigationStartingEventHandler>(
      [weak = weak_from_this()](ICoreWebView2*,
                                ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
        if (const auto self = weak.lock()) return self->navigate(args);
        return args->put_Cancel(TRUE);
      });
  const auto key = Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
      [parent = window_, id = id_](ICoreWebView2Controller*,
                                   ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
        UINT code = 0;
        COREWEBVIEW2_KEY_EVENT_KIND kind{};
        if (SUCCEEDED(args->get_KeyEventKind(&kind)) && SUCCEEDED(args->get_VirtualKey(&code)) &&
            kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && (code == 'W' || code == 'O') &&
            (::GetKeyState(VK_CONTROL) & 0x8000) && !(::GetKeyState(VK_MENU) & 0x8000)) {
          COREWEBVIEW2_PHYSICAL_KEY_STATUS keys{};
          if (SUCCEEDED(args->get_PhysicalKeyStatus(&keys)) && !keys.WasKeyDown)
            ::PostMessageW(parent, code == 'O' ? kOpenPlaces : WM_CLOSE, id, 0);
          return args->put_Handled(TRUE);
        }
        return S_OK;
      });
  const auto loaded = Callback<ICoreWebView2NavigationCompletedEventHandler>(
      [weak = weak_from_this()](ICoreWebView2*,
                                ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
        const auto self = weak.lock();
        if (!self || !self->window_) return S_OK;
        BOOL success = FALSE;
        if (SUCCEEDED(args->get_IsSuccess(&success)) && success) {
          ComPtr<ICoreWebView2NavigationCompletedEventArgs2> response;
          int status = 0;
          const auto source = self->trusted_source();
          if (FAILED(args->QueryInterface(IID_PPV_ARGS(&response))) ||
              FAILED(response->get_HttpStatusCode(&status)) || status != 200 || !source ||
              FAILED(self->view_->ExecuteScript(kWatchClicks, nullptr))) {
            self->fail();
            return S_OK;
          }
          self->loaded_ = source;
          ::PostMessageW(self->window_, kViewReady, self->id_, 0);
        } else {
          COREWEBVIEW2_WEB_ERROR_STATUS reason{};
          if (FAILED(args->get_WebErrorStatus(&reason)) ||
              reason != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED)
            self->fail();
        }
        return S_OK;
      });
  const auto failed = Callback<ICoreWebView2ProcessFailedEventHandler>(
      [weak = weak_from_this()](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*) -> HRESULT {
        if (const auto self = weak.lock()) self->fail();
        return S_OK;
      });
  if (FAILED(controller_->add_AcceleratorKeyPressed(key.Get(), &token)) ||
      FAILED(view_->add_NavigationStarting(main.Get(), &token)) ||
      FAILED(view_->add_NavigationCompleted(loaded.Get(), &token)) ||
      FAILED(view_->add_ProcessFailed(failed.Get(), &token)))
    return false;
  resize();
  const auto url = std::exchange(startup_url_, {});
  return SUCCEEDED(view_->Navigate(url.c_str()));
}

std::optional<PageSource> MapView::trusted_source() const {
  ComText source;
  if (!view_ || FAILED(view_->get_Source(&source.value)) || !source.value) return std::nullopt;
  return page_source(origin_, to_utf8(source.value));
}

HRESULT MapView::navigate(ICoreWebView2NavigationStartingEventArgs* args) {
  ComText uri;
  if (FAILED(args->get_Uri(&uri.value)) || !uri.value) return args->put_Cancel(TRUE);
  const auto url = to_utf8(uri.value);
  if (page_source(origin_, url)) {
    loaded_.reset();
    snapshot_ = {};
    action_.reset();
    checked_.reset();
    return S_OK;
  }
  const auto cancelled = args->put_Cancel(TRUE);
  BOOL user = FALSE, redirect = TRUE;
  if (FAILED(cancelled) || !loaded_ || !visible_ || action_ || !trusted_source() ||
      FAILED(args->get_IsUserInitiated(&user)) || FAILED(args->get_IsRedirected(&redirect)))
    return cancelled;
  if (auto action = snapshot_.action(origin_, url, user != FALSE, redirect != FALSE))
    choose(std::move(*action), std::string_view(url).substr(origin_.size()));
  return cancelled;
}

void MapView::choose(HomeAction action, std::string_view path) {
  JsonWriter quoted;
  quoted.string(path);
  const std::wstring script =
      L"document.maiorPlaceClick === " + to_wide(quoted.text()) + L" && " + kMayLeave;
  const auto callback = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
      [weak = weak_from_this(), generation = snapshot_.generation, action = std::move(action)](
          HRESULT result, LPCWSTR value) -> HRESULT {
        const auto self = weak.lock();
        if (self && self->window_ && self->loaded_ && self->snapshot_.generation == generation &&
            !self->action_ && SUCCEEDED(result) && value && std::wstring_view(value) == L"true") {
          self->action_ = action;
          ::PostMessageW(self->window_, kPlaceChosen, self->id_, 0);
        }
        return S_OK;
      });
  view_->ExecuteScript(script.c_str(), callback.Get());
}

std::optional<HomeAction> MapView::take_action() { return std::exchange(action_, std::nullopt); }

void MapView::publish(HomeSnapshot snapshot) {
  if (!loaded_ || !trusted_source()) return;
  action_.reset();
  snapshot_ = std::move(snapshot);
  const auto script = L"window.dispatchEvent(new CustomEvent('maior:places',{detail:" +
                      to_wide(snapshot_.json()) + L"}))";
  view_->ExecuteScript(script.c_str(), nullptr);
}

void MapView::home() {
  if (loaded_ && trusted_source())
    view_->ExecuteScript(L"window.dispatchEvent(new Event('maior:home'))", nullptr);
}

void MapView::resume() {
  if (loaded_ && trusted_source())
    view_->ExecuteScript(L"window.dispatchEvent(new Event('maior:resume'))", nullptr);
}

void MapView::check_ready() {
  check(LR"(document.querySelector('#app')?.dataset.homeState)", kMapReady, id_);
}

void MapView::check_switch(UINT_PTR candidate) { check(kMayLeave, kMaySwitch, candidate); }

void MapView::check(const wchar_t* code, UINT message, UINT_PTR candidate) {
  checked_id_ = candidate;
  checked_.reset();
  const auto callback = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
      [weak = weak_from_this(), message, candidate](HRESULT result, LPCWSTR value) -> HRESULT {
        const auto self = weak.lock();
        if (self && self->window_ && self->checked_id_ == candidate) {
          const std::wstring_view answer =
              self->loaded_ && SUCCEEDED(result) && value ? value : L"";
          if (message == kMapReady) {
            // WebView2 returns JSON. An absent value while the page starts is not a scan failure.
            if (answer == L"\"ready\"")
              self->checked_ = Check::ready;
            else if (answer == L"\"failed\"")
              self->checked_ = Check::failed;
            else
              self->checked_ = Check::waiting;
          } else {
            self->checked_ = answer == L"true" ? Check::ready : Check::failed;
          }
          ::PostMessageW(self->window_, message, candidate, 0);
        }
        return S_OK;
      });
  if (!loaded_ || !trusted_source() || FAILED(view_->ExecuteScript(code, callback.Get()))) {
    checked_ = message == kMapReady ? Check::waiting : Check::failed;
    ::PostMessageW(window_, message, candidate, 0);
  }
}

std::optional<MapView::Check> MapView::take_check(UINT_PTR candidate) {
  if (checked_id_ != candidate) return std::nullopt;
  return std::exchange(checked_, std::nullopt);
}

void MapView::show() {
  visible_ = true;
  resize();
}

void MapView::resize() {
  if (!controller_) return;
  RECT bounds{};
  if (::GetClientRect(window_, &bounds)) controller_->put_Bounds(bounds);
  controller_->put_IsVisible(visible_ && !::IsIconic(window_));
}

void MapView::move() {
  if (controller_) controller_->NotifyParentWindowPositionChanged();
}

void MapView::focus() {
  if (controller_) controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void MapView::fail() {
  loaded_.reset();
  action_.reset();
  checked_.reset();
  if (window_) ::PostMessageW(window_, kViewFailed, id_, 0);
}

void MapView::close() {
  window_ = nullptr;
  loaded_.reset();
  if (controller_) controller_->Close();
  view_.Reset();
  controller_.Reset();
  environment_.Reset();
  startup_url_.clear();
}

}  // namespace maior::os::win
