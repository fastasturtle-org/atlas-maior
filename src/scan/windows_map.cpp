#include "scan/windows_map.h"

#include <utility>

#include "scan/windows_recent.h"
#include "util/path_root.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
using State = HomeSnapshot::State;
constexpr UINT_PTR kMapTimer = 1;
constexpr std::size_t kMaxRetiring = 4;

fs::path local_folder(const fs::path& path) {
  if (!path.is_absolute() || !full_path(tree_path(path.native()))) return {};
  std::error_code issue;
  const auto folder = fs::canonical(path, issue);
  if (issue || !full_path(tree_path(folder.native())) || !fs::is_directory(folder, issue))
    return {};
  return folder;
}

}  // namespace

// Each helper and WebView posts the same unique id, even during handover. Late
// events from a closed pair cannot affect a subsequent map in the same HWND.
struct MapWindow::Session {
  Session(HWND parent, UINT_PTR serial, fs::path path, WindowLaunch launch)
      : id(serial),
        folder(std::move(path)),
        remember(launch == WindowLaunch::picker),
        helper(serial),
        view(std::make_shared<MapView>(parent, serial, false)) {}

  UINT_PTR id;
  fs::path folder;
  bool remember;
  WindowHelper helper;
  std::shared_ptr<MapView> view;
  ULONGLONG started = ::GetTickCount64();
  bool checking = false;
  bool opening_shown = false;
};

MapWindow::MapWindow(fs::path data, Places places, PlacesWindow::Picker picker,
                     WindowHelper::Spawn spawn)
    : data_(std::move(data)), places_(places), picker_(picker), spawn_(std::move(spawn)) {
  // Every new session reserves room to retire either it or its predecessor.
  retiring_.reserve(kMaxRetiring);
}

MapWindow::~MapWindow() { close(); }

bool MapWindow::start(HWND window, const FolderChoice& choice) {
  if (!window || window_) return false;
  window_ = window;
  return prepare(local_folder(choice.path), choice.launch);
}

bool MapWindow::prepare(const fs::path& folder, WindowLaunch launch) {
  collect();
  if (folder.empty() || pending_ || retiring_.size() == kMaxRetiring) return false;
  if (!::SetTimer(window_, kMapTimer, 125, nullptr)) return false;
  auto next = std::make_unique<Session>(window_, ++last_id_, folder, launch);
  if (!next->helper.start(window_, tree_path(folder.native()), launch, spawn_)) {
    if (next->helper.running()) retire(std::move(next));
    return false;
  }
  pending_ = std::move(next);
  return true;
}

void MapWindow::publish(State state) {
  if (!current_) return;
  busy_ = state == State::busy;
  current_->view->publish({++generation_, places_(), recent_folders(data_), state});
}

void MapWindow::show_root() {
  publish();
  current_->view->resume();
}

void MapWindow::retire(std::unique_ptr<Session> session) {
  // WebView2 belongs to the window thread. Only the helper outlives the handover.
  session->view->close();
  session->view.reset();
  session->helper.request_close();
  retiring_.push_back(std::move(session));
}

void MapWindow::collect() {
  std::erase_if(retiring_, [&](const auto& session) {
    if (!session->helper.finished()) return false;
    if (!session->helper.close()) clean_ = false;
    return true;
  });
}

MapWindow::Result MapWindow::fail(Result problem) {
  if (!current_) return problem;
  retire(std::move(pending_));
  publish(State::open_error);
  return Result::handled;
}

MapWindow::Result MapWindow::on_session(Session& session) {
  const auto event = session.helper.next();
  if (!event) return Result::handled;
  switch (event->kind) {
    case WindowEvent::Kind::closed:
      return &session == current_.get() ? Result::helper_error : fail(Result::helper_error);
    case WindowEvent::Kind::reused:
      if (session.remember) remember_folder(data_, session.folder.native());
      if (!current_) return Result::close;
      retire(std::move(pending_));
      publish();
      return Result::handled;
    case WindowEvent::Kind::focus:
      if (&session == current_.get()) {
        // An explicit reopen of the current root supersedes a pending choice on Home.
        // Messages still queued for the retired view carry its own session id.
        if (pending_) retire(std::move(pending_));
        show_root();
      }
      return Result::raise;
    case WindowEvent::Kind::ready:
      if (!session.view->start(data_ / L"WebView2", event->url)) return fail(Result::runtime_error);
      if (current_ || session.opening_shown) return Result::handled;
      session.opening_shown = true;
      return Result::raise;
  }
  return Result::handled;
}

void MapWindow::choose(HomeAction action) {
  if (busy_) return;
  if (action.kind == HomeAction::Kind::clear) {
    publish(clear_recent_folders(data_) ? State::idle : State::clear_error);
    return;
  }
  publish(State::busy);
  if (action.kind == HomeAction::Kind::browse) {
    auto picked = picker_(window_);
    // The native picker pumps messages and can receive a focus request too.
    if (!window_ || !busy_) return;
    if (!picked) return publish();
    action.path = std::move(*picked);
  }
  const auto folder = local_folder(action.path);
  if (folder == current_->folder) {
    remember_folder(data_, folder.native());
    return show_root();
  }
  if (!prepare(folder, WindowLaunch::picker)) publish(State::open_error);
}

void MapWindow::update_title() {
  const auto source = current_->view->remote() ? L"SSH" : display_place(current_->folder.native());
  ::SetWindowTextW(window_, (L"Atlas Maior — " + source).c_str());
}

MapWindow::Result MapWindow::commit() {
  if (!pending_->view->loaded() || !pending_->helper.running()) return fail(Result::runtime_error);
  auto previous = std::exchange(current_, std::move(pending_));
  if (previous) retire(std::move(previous));
  current_->view->show();
  update_title();
  if (current_->remember) remember_folder(data_, current_->folder.native());
  publish();
  if (::GetForegroundWindow() == window_) focus();
  return Result::handled;
}

MapWindow::Result MapWindow::event(UINT message, WPARAM id) {
  if (message == WM_TIMER) {
    if (id != kMapTimer) return Result::handled;
    collect();
    if (!pending_) {
      if (!draining() && window_) ::KillTimer(window_, kMapTimer);
      return Result::handled;
    }
    if (::GetTickCount64() - pending_->started >= 45'000) return fail(Result::runtime_error);
    // Places has already closed. Give a slow helper one timer tick to report reuse,
    // then show the folder without waiting for its URL. A CLI reuse stays hidden.
    if (!current_ && pending_->remember && !pending_->opening_shown) {
      pending_->opening_shown = true;
      return Result::raise;
    }
    if (current_ && pending_->view->loaded() && !pending_->checking) {
      pending_->checking = true;
      pending_->view->check_ready();
    }
    return Result::handled;
  }
  if (message == WM_DEVICECHANGE) {
    if (!busy_) publish();
    return Result::handled;
  }
  const bool next = pending_ && pending_->id == id;
  if (!next && (!current_ || current_->id != id)) return Result::handled;
  auto& session = next ? *pending_ : *current_;
  switch (message) {
    case kSessionEvent:
      return on_session(session);
    case kOpenPlaces:
      if (!next && !busy_) {
        publish();
        session.view->home();
      }
      break;
    case kPlaceChosen:
      if (!next && !busy_) {
        if (auto action = session.view->take_action()) choose(std::move(*action));
      }
      break;
    case kViewReady:
      if (!next) {
        if (!session.view->loaded()) break;
        update_title();
        publish(busy_ ? State::busy : State::idle);
      } else if (!current_) {
        return commit();
      } else {
        session.view->publish({++generation_, places_(), recent_folders(data_), State::busy});
        session.checking = true;
        session.view->check_ready();
      }
      break;
    case kViewFailed:
      return next ? fail(Result::runtime_error) : Result::runtime_error;
    case kMapReady:
      if (next && current_) {
        if (const auto ready = session.view->take_check(id)) {
          if (*ready == MapView::Check::failed) return fail(Result::helper_error);
          if (*ready == MapView::Check::ready)
            current_->view->check_switch(id);
          else
            session.checking = false;
        }
      }
      break;
    case kMaySwitch:
      if (next && current_) {
        if (const auto safe = current_->view->take_check(id))
          return *safe == MapView::Check::ready ? commit() : fail(Result::helper_error);
      }
      break;
  }
  return Result::handled;
}

void MapWindow::resize() {
  if (current_) current_->view->resize();
  if (pending_) pending_->view->resize();
}

void MapWindow::move() {
  if (current_) current_->view->move();
  if (pending_) pending_->view->move();
}

void MapWindow::focus() {
  if (current_) current_->view->focus();
}

ICoreWebView2* MapWindow::page() const { return current_ ? current_->view->page() : nullptr; }

std::wstring_view MapWindow::opening_folder() const {
  if (current_ || !pending_) return {};
  return pending_->folder.native();
}

ICoreWebView2* MapWindow::pending_page() const {
  return pending_ ? pending_->view->page() : nullptr;
}

bool MapWindow::close() {
  if (window_) ::KillTimer(window_, kMapTimer);
  // Start all shutdowns before joining any reader. Their deadlines run in parallel.
  if (pending_) retire(std::move(pending_));
  if (current_) {
    current_->view->close();
    if (!current_->helper.close()) clean_ = false;
    current_.reset();
  }
  for (const auto& session : retiring_)
    if (!session->helper.close()) clean_ = false;
  retiring_.clear();
  window_ = nullptr;
  return clean_;
}

}  // namespace maior::os::win
