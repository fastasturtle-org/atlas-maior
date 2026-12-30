#include "scan/windows_map.h"

#include <utility>

#include "scan/windows_recent.h"
#include "util/path_root.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
using State = HomeSnapshot::State;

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
  Session(HWND parent, UINT_PTR serial, fs::path path, WindowLaunch launch, bool visible)
      : id(serial),
        folder(std::move(path)),
        remember(launch == WindowLaunch::picker),
        helper(serial),
        view(std::make_shared<MapView>(parent, serial, visible)) {}

  UINT_PTR id;
  fs::path folder;
  bool remember;
  WindowHelper helper;
  std::shared_ptr<MapView> view;
  ULONGLONG started = ::GetTickCount64();
  bool checking = false;
};

MapWindow::MapWindow(fs::path data, Places places, PlacesWindow::Picker picker)
    : data_(std::move(data)), places_(places), picker_(picker) {}

MapWindow::~MapWindow() { close(); }

bool MapWindow::start(HWND window, const FolderChoice& choice) {
  if (!window || window_) return false;
  window_ = window;
  return prepare(local_folder(choice.path), choice.launch);
}

bool MapWindow::prepare(const fs::path& folder, WindowLaunch launch) {
  if (folder.empty() || pending_) return false;
  auto next = std::make_unique<Session>(window_, ++last_id_, folder, launch, !current_);
  if (!next->helper.start(window_, tree_path(folder.native()), launch) ||
      !::SetTimer(window_, next->id, 125, nullptr))
    return false;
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

bool MapWindow::discard() {
  if (!pending_) return true;
  auto session = std::move(pending_);
  ::KillTimer(window_, session->id);
  session->view->close();
  return session->helper.close();
}

MapWindow::Result MapWindow::fail(Result problem) {
  if (!current_) return problem;
  discard();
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
      discard();
      publish();
      return Result::handled;
    case WindowEvent::Kind::focus:
      if (&session == current_.get() && !busy_) show_root();
      return Result::raise;
    case WindowEvent::Kind::ready:
      if (!session.view->start(data_ / L"WebView2", event->url)) return fail(Result::runtime_error);
      return current_ ? Result::handled : Result::raise;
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
    if (!window_) return;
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

MapWindow::Result MapWindow::commit() {
  if (!pending_->view->loaded() || !pending_->helper.running()) return fail(Result::runtime_error);
  ::KillTimer(window_, pending_->id);
  auto previous = std::exchange(current_, std::move(pending_));
  if (previous) previous->view->close();
  current_->view->show();
  const auto title = L"Atlas Maior — " + display_place(current_->folder.native());
  ::SetWindowTextW(window_, title.c_str());
  if (current_->remember) remember_folder(data_, current_->folder.native());
  publish();
  if (::GetForegroundWindow() == window_) focus();
  if (previous && !previous->helper.close()) clean_ = false;
  return Result::handled;
}

MapWindow::Result MapWindow::event(UINT message, WPARAM id) {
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
    case WM_TIMER:
      if (!next) break;
      if (::GetTickCount64() - session.started >= 45'000) return fail(Result::runtime_error);
      if (current_ && session.view->loaded() && !session.checking) {
        session.checking = true;
        session.view->check_ready();
      }
      break;
    case kMapReady:
      if (next && current_) {
        if (const auto ready = session.view->take_check(id)) {
          if (*ready)
            current_->view->check_switch(id);
          else
            session.checking = false;
        }
      }
      break;
    case kMaySwitch:
      if (next && current_) {
        if (const auto safe = current_->view->take_check(id))
          return *safe ? commit() : fail(Result::helper_error);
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

bool MapWindow::close() {
  if (!discard()) clean_ = false;
  if (current_) {
    current_->view->close();
    if (!current_->helper.close()) clean_ = false;
    current_.reset();
  }
  window_ = nullptr;
  return clean_;
}

}  // namespace maior::os::win
