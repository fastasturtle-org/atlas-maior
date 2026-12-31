"""Exercise the installed Linux pair in a disposable home and private X server."""

import argparse
from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
from unittest.mock import Mock, patch


def check(ok, text):
    if not ok:
        raise RuntimeError(text)


def load(path):
    loader = SourceFileLoader("atlas", str(path))
    atlas = module_from_spec(spec_from_loader(loader.name, loader))
    loader.exec_module(atlas)
    return atlas


def environment(temp):
    for name in ("home", "tmp", "run"):
        (temp / name).mkdir(mode=0o700)
    # Keep the chooser local. A GVfs discovery service can outlive a disposable session.
    return dict(PATH="/usr/bin:/bin", LANG="C.UTF-8", HOME=str(temp / "home"),
                TMPDIR=str(temp / "tmp"), XDG_RUNTIME_DIR=str(temp / "run"),
                GIO_USE_VFS="local", GIO_USE_VOLUME_MONITOR="unix", GIO_USE_NETWORK_MONITOR="base",
                GSETTINGS_BACKEND="memory", NO_AT_BRIDGE="1", GTK_USE_PORTAL="0", LIBGL_ALWAYS_SOFTWARE="1")


def check_disks(atlas):
    def mount(path, name="Test", *, native=True, shadow=False, kind="device", device="/dev/test", drive=False):
        root = SimpleNamespace(is_native=lambda: native, get_path=lambda: path)
        identifiers = {"class": kind, "unix-device": device}
        volume = SimpleNamespace(get_identifier=identifiers.get) if kind else None
        return SimpleNamespace(get_root=lambda: root, get_name=lambda: name, is_shadowed=lambda: shadow,
                               get_volume=lambda: volume, get_drive=lambda: drive)

    mounts = [
        mount("/"), mount("/home/me"), mount("/mnt/alias", shadow=True), mount("relative"),
        mount("/run/remote", native=False), mount("/mnt/share", kind="network"),
        mount("/tmp/virtual", kind=None), mount("/media/disk", "Backup"),
        mount("/media/disk", "Backup"), mount("/media/a b", "a\nb", kind=None, drive=True),
    ]
    check(atlas.mounted_disks(mounts, "/home/me") == [("/media/a b", "a?b"), ("/media/disk", "Backup")],
          "Unexpected disk shortcuts")
    check(not atlas.mounted_disks([], "/home/me"), "Unexpected disk without a mount")


def check_history(atlas, temp):
    history = atlas.RecentFolders()
    history.path = temp / "history/recent-folders.json"
    check(history.read() == [] and not history.path.exists(), "Reading created a history file")
    places = [temp / f"Folder – {i}" for i in range(13)]
    for path in places:
        check(history.update(path), "Could not save folder")
    check(history.read() == [str(path) for path in places[::-1][:10]], "Wrong ten-folder history")
    check(history.update(places[-2]) and history.read()[:2] == [str(places[-2]), str(places[-1])]
          and len(set(history.read())) == 10, "Duplicate entry")
    check((history.path.stat().st_mode & 0o777) == 0o600, "History is not private")
    check((history.path.parent.stat().st_mode & 0o777) == 0o700, "Unexpected history directory mode")
    history.path.write_text("invalid")
    check(history.read() == [], "Corrupt history loaded")
    history.path.write_text(json.dumps([".", "/a/../b", "//remote", None, "/foo\0bar", 9, "/a", "/a"]))
    check(history.read() == ["/a"], "Accepted invalid folder history")
    history.path.chmod(0o644)
    check(not history.read(), "Public history read")
    history.path.unlink()
    os.mkfifo(history.path, 0o600)
    check(not history.read(), "Accepted a pipe as history")
    history.path.unlink()
    target = temp / "other.json"
    target.write_text('["/other"]')
    target.chmod(0o600)
    history.path.symlink_to(target)
    check(not history.read() and history.update(places[0]) and target.read_text() == '["/other"]',
          "History followed a link")
    check(history.update() and not history.path.exists() and target.is_file(), "Clear changed other data")
    check(history.update(), "Clear failed after an independent clear")
    alias = temp / "linked-state"
    alias.symlink_to(temp)
    history.path = alias / target.name
    check(not history.read() and not history.update(places[0]) and target.read_text() == '["/other"]',
          "Used a linked state directory")
    history.path = target / "no-directory"
    check(not history.read() and not history.update(places[0]), "Used an unavailable state directory")


def check_commands(atlas):
    origin = "http://127.0.0.1:23456"
    prefix = origin + "/.maior/places/12/"
    path = "/home/Gallery ' & 日本"
    data, actions = atlas.home_choices(12, "/home/fixture", [], [path])
    check(data["places"] == [dict(name="Home", path="/home/fixture", kind="home"),
                             dict(name="File system", path="/", kind="drive")], "Wrong Home places")
    check(data["recent"] == [dict(name="Gallery ' & 日本", path=path, kind="folder")], "Wrong recent")
    for key in ("browse", "clear", "place/0", "place/1", "recent/0"):
        check(atlas.home_action(origin, prefix + key, 12, actions) == key, "Rejected command")
    for bad in ("browse/", "/clear", "clear?", "clear#", "clear?q=1", "clear#hello", "CLEAR",
                "place/", "place/-1", "place/01", "place/1/", "place/２", "place/2", "recent/1",
                "recent/0/..", "recent/%30", "place/0\n", "place/999999999999999999",
                "recent/0/other", "recent/" + path):
        check(atlas.home_action(origin, prefix + bad, 12, actions) is None, "Accepted malformed command")
    for bad in (prefix.replace("/12/", "/11/"), prefix.replace("/12/", "/012/"),
                prefix.replace("23456", "23457"), prefix.replace("127.0.0.1", "localhost"),
                prefix.replace("127.0.0.1", "user@127.0.0.1"), prefix.replace("http:", "https:"),
                prefix.replace("/.maior/", "/foo/../.maior/")):
        check(atlas.home_action(origin, bad + "clear", 12, actions) is None, "Accepted stale or foreign link")

    policy = SimpleNamespace(NAVIGATION_ACTION=1, RESPONSE=2, NEW_WINDOW_ACTION=3)
    webkit = SimpleNamespace(PolicyDecisionType=policy, NavigationType=SimpleNamespace(LINK_CLICKED=1))
    gtk = SimpleNamespace(accelerator_get_default_mod_mask=lambda: 7)
    with patch.object(atlas, "WebKit2", webkit, create=True), patch.object(atlas, "Gtk", gtk, create=True):
        def link(kind=policy.NAVIGATION_ACTION, click=True, user=True, redirect=False,
                 target=None, method="GET", button=1, modifiers=0, address=prefix + "clear"):
            request = SimpleNamespace(get_uri=lambda: address, get_http_method=lambda: method)
            action = SimpleNamespace(get_request=lambda: request, get_navigation_type=lambda: int(click),
                                     is_user_gesture=lambda: user, is_redirect=lambda: redirect,
                                     get_frame_name=lambda: target, get_mouse_button=lambda: button,
                                     get_modifiers=lambda: modifiers)
            decision = Mock()
            decision.get_navigation_action.return_value = action
            calls = []
            atlas.decide(None, decision, kind, origin, calls.append)
            check(decision.ignore.call_count == 1 and not decision.use.called, "Link was navigated")
            return bool(calls)

        check(link() and link(button=0), "Valid pointer or keyboard activation failed")
        for invalid in [dict(user=False), dict(click=False), dict(redirect=True), dict(target="frame"),
                        dict(target="_blank"), dict(kind=policy.NEW_WINDOW_ACTION), dict(method="POST"),
                        dict(address=prefix.replace("23456", "23457") + "clear"), dict(button=2),
                        dict(modifiers=1)]:
            check(not link(**invalid), "Unexpected activation")


def check_switches(atlas, temp):
    # Keep asynchronous checks separate from the GTK display and the real session registry.
    class Page:
        def __init__(self, origin):
            self.origin = origin
            self.route = "/"
            self.probes = []
            self.events = []
            self.grab_focus = Mock()
            self.destroy = Mock()

        def get_uri(self):
            return self.origin + self.route

        def evaluate_javascript(self, script, length, world, uri, cancel, callback, user):
            if callback:
                self.probes.append((script, callback))
            else:
                self.events.append(script)

        def resolve(self, expected, value):
            script, callback = self.probes.pop(0)
            check(expected in script and "window.frames.length === 0" in script, "Wrong page guard")
            callback(self, value, None)

        def evaluate_javascript_finish(self, result):
            return SimpleNamespace(to_boolean=lambda: bool(result), to_string=lambda: str(result))

        def snapshot(self):
            event = next(s for s in reversed(self.events) if "maior:places" in s)
            return json.loads(event.split("{detail:", 1)[1][:-3])

    a, b = temp / "Map A", temp / "Map B – 日本"
    a.mkdir()
    b.mkdir()
    app = Mock(welcome=None)
    app.windows = set()
    app.history.read.return_value = [str(a), str(b), str(temp / "Missing")]
    app.history.update.return_value = True
    gtk, glib = Mock(), SimpleNamespace(Error=RuntimeError, SOURCE_REMOVE=False, timeout_add=Mock(return_value=7))
    display = gtk.Window.return_value.get_display.return_value
    display.get_primary_monitor.return_value = display.get_monitor.return_value = None
    events = SimpleNamespace(STARTED=0, COMMITTED=2, FINISHED=3)
    webkit = SimpleNamespace(LoadEvent=events)
    with (patch.object(atlas, "Gtk", gtk, create=True), patch.object(atlas, "GLib", glib, create=True),
          patch.object(atlas, "WebKit2", webkit, create=True), patch.object(atlas, "current_mounts", return_value=[]),
          patch.object(atlas.Path, "home", return_value=temp),
          patch.object(atlas, "choose_folder", return_value=None) as picker,
          patch.object(atlas.MapWindow, "header"), patch.object(atlas.MapSession, "start")):
        window = atlas.MapWindow(app, a, False)
        app.windows.add(window)
        native = window.window
        old = window.current
        old.origin = "http://127.0.0.1:23450"
        old.view = page = Page(old.origin)
        old.child = Mock()
        old.load_changed(page, events.FINISHED)
        check(page.snapshot()["generation"] == 1 and not app.history.update.called, "CLI root added to history")
        bar = native.get_titlebar()
        for route in ["/?theme=dark#@h-0123456789/private;2", "/#@invalid"]:
            page.route = route
            for event in (events.STARTED, events.COMMITTED, events.FINISHED):
                old.load_changed(page, event)
            native.set_title.assert_called_with("Atlas Maior — SSH")
            bar.set_title.assert_called_with(atlas.APP)
            bar.set_subtitle.assert_called_with("SSH")
            bar.set_tooltip_text.assert_called_with("SSH")
            window.copy_item.set_sensitive.assert_called_with(False)
            window.copy_root()
            gtk.Clipboard.get.assert_not_called()
        page.route = "/#/local%23@folder"
        old.load_changed(page, events.STARTED)
        old.load_changed(page, events.FINISHED)  # No commit: the SSH document stays.
        native.set_title.assert_called_with("Atlas Maior — SSH")
        for event in (events.STARTED, events.COMMITTED, events.FINISHED):
            old.load_changed(page, event)
        native.set_title.assert_called_with(f"{atlas.APP} — {a}")
        bar.set_subtitle.assert_called_with(str(a))
        window.copy_item.set_sensitive.assert_called_with(True)

        def link(key):
            return window.current.origin + f"/.maior/places/{window.generation}/" + key

        def request(key, accepted=True):
            window.current.request_action(link(key))
            window.view.resolve(atlas.SWITCH_SAFE, accepted)

        def begin():
            request("recent/1")
            check(page.snapshot()["busy"], "Missing busy state")
            page.resolve(atlas.SWITCH_SAFE, True)
            pending = window.pending
            check(pending.root == b and window.current is old and not old.closed, "Replaced map too soon")
            pending.child = Mock()
            pending.child.poll.return_value = None
            return pending

        def loaded(pending, state="ready"):
            pending.origin = "http://127.0.0.1:23451"
            pending.view = Page(pending.origin)
            pending.load_changed(pending.view, events.FINISHED)
            check(window.current is old, "Switched before the new map was ready")
            pending.view.resolve(atlas.MAP_STATE, state)

        stale = link("clear")
        gdk = SimpleNamespace(KEY_o=ord("o"), keyval_to_lower=lambda key: key,
                              ModifierType=SimpleNamespace(CONTROL_MASK=4))
        gtk.accelerator_get_default_mod_mask.return_value = 7
        with patch.object(atlas, "Gdk", gdk, create=True):
            event = SimpleNamespace(state=gdk.ModifierType.CONTROL_MASK, keyval=gdk.KEY_o)
            check(window.key(native, event), "Map did not handle Ctrl+O")
        app.show_welcome.assert_not_called()
        check("maior:home" in page.events[-1] and window.current is old, "Did not open Home in the map")
        old.request_action(stale)
        check(not window.busy and not app.history.update.called, "Used stale action")
        request("clear", False)
        check(not app.history.update.called, "Cleared during unsafe state")
        request("recent/0")
        check("maior:resume" in page.events[-1] and window.current is old, "Reopened the current map")
        request("browse")
        check(picker.call_count == 1 and not page.snapshot()["busy"], "Picker did not cancel")
        request("recent/2")
        check(page.snapshot()["error"] == "open" and not window.pending, "Lost unavailable-folder message")
        for result in ("failed", "scan-failed", "waiting-then-failed", "reused", "focus", "conflict"):
            pending = begin()
            old.request_action(link("clear"))
            check(not page.probes and not app.history.update.called, "Processed a second command")
            if result == "failed":
                pending.fail()
            elif result in ("scan-failed", "waiting-then-failed"):
                if result == "scan-failed":
                    loaded(pending, "failed")
                else:
                    loaded(pending, "waiting")
                    check(window.pending is pending and window.busy and not pending.closed, "Dropped a loading page")
                    glib.timeout_add.assert_called_once_with(100, pending.wait_for_map)
                    pending.wait_for_map()
                    pending.view.resolve(atlas.MAP_STATE, "failed")
                check(window.pending is None and page.snapshot().get("error") == "open",
                      "A failed first scan did not immediately restore the old map")
                check(not pending.poll and not page.probes and not app.history.update.called,
                      "Tried to commit a failed replacement")
            elif result == "reused":
                window.reused(pending)
            elif result == "focus":
                window.resume()
            else:
                loaded(pending)
                page.resolve(atlas.SWITCH_SAFE, False)
            check(pending.closed and pending.child.stdin.close.called and app.reap.call_args.args[0] is pending.child,
                  "Staged process survived cancellation")
            check(window.current is old and not old.closed and not page.snapshot()["busy"], "Lost current root")
        pending = begin()
        loaded(pending)
        page.resolve(atlas.SWITCH_SAFE, True)
        check(window.current is pending and window.root == b and window.window is native and app.windows == {window},
              "Windows changed during handover")
        native.set_title.assert_called_with(f"{atlas.APP} — {b}")
        old.load_changed(page, events.FINISHED)
        native.set_title.assert_called_with(f"{atlas.APP} — {b}")
        check(old.closed and page.destroy.called and old.child.stdin.close.called and not pending.closed,
              "Old helper survived or new map was closed")
        app.history.update.assert_called_once_with(b)
        check(window.view.snapshot()["generation"] > page.snapshot()["generation"], "Generation reused")
        request("clear")
        app.history.update.assert_called_with()
        app.history.update.return_value = False
        request("clear")
        check(window.view.snapshot()["error"] == "clear", "Lost Clear failure")
        window.destroyed()
        check(not app.windows and pending.closed and pending.child.stdin.close.called, "Leaked the remaining session")


def policy_checks(launcher, temp):
    atlas = load(launcher)
    check_commands(atlas)
    check_switches(atlas, temp)
    print("ok: Home command scope, cancellation, errors, focus, reuse, handover and cleanup")


def headless(launcher, temp, env):
    policy_checks(launcher, temp)
    atlas = load(launcher)
    check_disks(atlas)
    check_history(atlas, temp)
    folder = temp / "test folder"
    folder.mkdir()
    (folder / "test").write_bytes(b"fixture")
    cli = launcher.with_name("maior")

    def run(argv, status, extra=None):
        p = subprocess.run(argv, env=env | (extra or {}), cwd=temp, capture_output=True,
                           input=b"", timeout=12)
        check(p.returncode == status, "Unexpected exit status")
        return p

    check(b"No graphical display" in run([launcher], 2).stderr, "Missing CLI hint")
    for args in (["--", "."], ["--allow-delete", str(folder)], ["--", str(folder), "extra"]):
        check(b"Usage:" in run([launcher, *args], 2).stderr, "Accepted unexpected arguments")
    missing = run(["/usr/bin/python3", "-IS", launcher], 1, {"DISPLAY": ":unused"})
    check(b"gir1.2-webkit2-4.1" in missing.stderr, "Missing runtime hint")
    result = run([cli, "scan", "--json", "--", folder], 0, {"PATH": ""})
    check(json.loads(result.stdout)["root"]["files"] == 1, "Headless scan failed")
    host = run([cli, "serve", "--no-open", "--exit-on-eof", "--", folder], 0, {"PATH": ""})
    atlas.origin_of(host.stdout.decode().strip())
    check(not json.loads(run([cli, "status", "--json"], 3).stdout)["sessions"],
          "An SSH host session entered local discovery")

    tree = "l-0123456789abcdef"
    origin = "http://127.0.0.1:10101"
    url = origin + "/#token=" + "a" * 64
    event = dict(event="ready", root_path=str(folder), tree=tree, url=url)
    check(atlas.event_from(json.dumps(event).encode(), folder, False) == event, "Rejected local ready")
    for uri in (origin + "/?token=bad", origin + "1/", "file:///tmp/", "https://example.invalid/",
                origin.replace("127.0.0.1", "localhost") + "/", origin + "/api/v1/status"):
        try:
            atlas.event_from(json.dumps(event | dict(url=uri)).encode(), folder, False)
        except ValueError:
            pass
        else:
            raise RuntimeError("Accepted an invalid startup URL")
    for wrong in (dict(tree="remote"), dict(root_path="wrong"), dict(event="reused"), dict(extra="bad")):
        try:
            atlas.event_from(json.dumps(event | wrong).encode(), folder, False)
        except ValueError:
            pass
        else:
            raise RuntimeError("Accepted the wrong session")
    check(atlas.allowed_page(origin, origin + "/?theme=dark#sheet"), "Blocked local navigation")
    for uri in ("file:///tmp/", "about:blank", "https://example.invalid/", origin + "1/",
                origin + "@example.invalid/", origin + "/api/v1/status"):
        check(not atlas.allowed_page(origin, uri), "Allowed foreign navigation")
    copy = temp / "atlas-maior"
    shutil.copyfile(launcher, copy)
    (temp / "maior").symlink_to(cli)
    try:
        load(copy).program()
    except OSError:
        pass
    else:
        raise RuntimeError("Accepted a symlinked helper")
    print("ok: places, private history, arguments, display, missing runtime, CLI scan and SSH host, navigation")


def window(launcher, shots):
    home = Path(os.environ["HOME"])
    check(os.environ["GDK_BACKEND"] == "x11" and Path(os.environ["XAUTHORITY"]).is_relative_to(home.parent),
          "Window checks require the disposable X server")
    atlas = load(launcher)
    atlas.Gdk, atlas.GLib, atlas.Gtk, atlas.WebKit2 = atlas.load_desktop()
    Gtk, GLib, Gdk = atlas.Gtk, atlas.GLib, atlas.Gdk
    check(Gtk.init_check()[0], "Cannot open the disposable display")
    errors = []
    atlas.message = errors.append
    app = atlas.Atlas()
    root = home / "Atlas Studio"
    examples = (("Source", "layout.cpp"), ("Build", "map.o"), ("Sketches", "draft.svg"),
                ("Examples", "gallery.jpg"), ("Notes", "log.txt"), ("Prints", "atlas.pdf"),
                ("Archive", "winter.tar"))
    for index, (name, sample) in enumerate(examples):
        directory = root / name
        directory.mkdir(parents=True)
        (directory / sample).write_bytes(b"a" * (16384 * (index + 1)))
    other = home / "Project B – 日本"
    other.mkdir()
    (other / "sample").write_bytes(b"other")
    saved = other / "Generated"
    saved.mkdir()
    (saved / "keep").write_bytes(b"keep")
    (saved / "item").write_bytes(b"review")
    state = home / ".local/state/maior/delete-set.json"
    state.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    review = dict(root=str(other), generation=1, members=[dict(path=str(saved), kept=[str(saved / "keep")])])
    with os.fdopen(os.open(state, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600), "w") as stream:
        json.dump(dict(format=1, sets=[review]), stream)

    def until(test, why, timeout=12):
        deadline = time.monotonic() + timeout
        while not test():
            check(time.monotonic() < deadline, why)
            GLib.MainContext.default().iteration(False)
            time.sleep(0.002)

    def settle(delay=0.25):
        until_time = time.monotonic() + delay
        until(lambda: time.monotonic() >= until_time, "Idle timeout")

    def places():
        dialog = Gtk.FileChooserDialog(action=Gtk.FileChooserAction.SELECT_FOLDER)
        try:
            dialog.set_extra_widget(atlas.places_bar(dialog))
            dialog.show_all()
            _, user, system, disks = dialog.get_extra_widget().get_children()
            check(isinstance(disks, Gtk.MenuButton), "Missing disk menu")
            system.clicked()
            until(lambda: dialog.get_current_folder() == "/", "Missing root shortcut")
            user.clicked()
            until(lambda: dialog.get_current_folder() == str(home), "Wrong home shortcut")
            menu = disks.get_popup()
            menu.show()
            check(menu.get_children(), "Empty disk menu")
            menu.hide()
        finally:
            dialog.destroy()

    def picker(selected):
        deadline = time.monotonic() + 6
        requested = False

        def respond():
            nonlocal requested
            for dialog in Gtk.Window.list_toplevels():
                if isinstance(dialog, Gtk.FileChooserDialog) and dialog.get_visible():
                    if not selected or time.monotonic() > deadline:
                        dialog.response(Gtk.ResponseType.CANCEL)
                        return GLib.SOURCE_REMOVE
                    if not requested:
                        dialog.set_filename(str(selected))
                        requested = True
                    elif dialog.get_filename() == str(selected):
                        dialog.response(Gtk.ResponseType.ACCEPT)
                        return GLib.SOURCE_REMOVE
            return GLib.SOURCE_CONTINUE
        GLib.timeout_add(100, respond)

    def cli(*args):
        p = subprocess.run([launcher.with_name("maior"), *args, "--json"], cwd=root,
                           capture_output=True, timeout=10)
        check(p.returncode in (0, 3) and b"token" not in p.stdout, "Unexpected CLI result")
        return json.loads(p.stdout)

    def js(view, expression):
        results = []

        def done(view, result, _):
            try:
                results.append(view.evaluate_javascript_finish(result).to_boolean())
            except GLib.Error:
                results.append(False)

        view.evaluate_javascript("Boolean(" + expression + ")", -1, None, None, None, done, None)
        until(lambda: results, "Web view did not reply", 3)
        return results[0]

    def ready(path):
        item = next(w for w in app.windows if w.root == path)
        until(lambda: errors or item.view and not item.view.is_loading(), "View did not load")
        check(not errors and not item.closed, "Window closed on load")
        until(lambda: js(item.view, "document.querySelector('#screen')?.hidden && "
                        "document.querySelector('.map-surface canvas')?.width > 20"), "Missing embedded map")
        check(js(item.view, "!location.href.includes('token=') && performance.getEntriesByType('resource')"
                 ".every(r => !r.name.includes('token='))"), "Credential retained in an address")
        check(item.view.get_context().is_ephemeral(), "Persistent WebKit context")
        return item

    def shortcut(item, key):
        event = SimpleNamespace(state=Gdk.ModifierType.CONTROL_MASK, keyval=key)
        return item.key(item.window, event)

    def page_key(view, key, ctrl=False):
        event = json.dumps(dict(key=key, ctrlKey=ctrl, bubbles=True, cancelable=True))
        js(view, f"document.body.dispatchEvent(new KeyboardEvent('keydown', {event}))")

    def pictures(item):
        shots.mkdir(parents=True, exist_ok=True)
        native = item.window.get_window()
        border = native.get_width() - item.view.get_allocated_width()
        decorations = native.get_height() - item.view.get_allocated_height()
        for size, w, h in (("wide", 1280, 800), ("narrow", 470, 800)):
            item.window.resize(w - border, h - decorations)
            until(lambda: js(item.view, f"innerWidth === {w - border} && "
                             "document.querySelector('.map-surface')?.clientWidth > 200"),
                  "Map did not adapt to the requested width")
            settle(0.5)
            for theme, scheme in (("day", "light"), ("night", "dark")):
                if not js(item.view, f"document.documentElement.dataset.scheme === '{scheme}'"):
                    page_key(item.view, "t")
                until(lambda: js(item.view, f"document.documentElement.dataset.scheme === '{scheme}'"),
                      "Theme shortcut failed")
                settle(1)
                pix = Gdk.pixbuf_get_from_window(native, 0, 0, native.get_width(), native.get_height())
                pix.savev(str(shots / f"{size}-{theme}.png"), "png", [], [])

    def welcome_checks():
        from gi.repository import Pango

        app.show_welcome()
        start = app.welcome
        until(lambda: start.window.get_mapped(), "No welcome window")
        check(not cli("status")["sessions"] and not app.windows, "Scanned without a selection")
        check(len(start.locations.get_children()) >= 2 and not start.clear.get_visible(),
              "Missing local places or unexpected recent folders")
        check(start.locations.get_children()[0].get_tooltip_text() == str(home) and
              start.locations.get_children()[1].get_tooltip_text() == "/", "Incorrect places")
        home_button = start.locations.get_children()[0]
        home_text = home_button.get_child().get_children()[1].get_children()
        check([label.get_text() for label in home_text] == ["Home", str(home)],
              "Place title or subtitle lost")
        empty, = start.recent.get_children()
        check(isinstance(empty, Gtk.Label) and "Folders you open" in empty.get_text(), "Missing empty state")
        picker(None)
        check(shortcut(start, Gdk.KEY_o), "Browse shortcut failed")
        check(start.window.get_visible() and not cli("status")["sessions"], "Cancel closed the welcome window")
        saved = ("/home/atlas/Studio/Prints", "/home/atlas/Studio/Maps", "/home/atlas/Projects/North Coast",
                 "/home/atlas/Studio/Research/Archive/2026/Published editions/Gallery")
        start.home = "/home/atlas"
        start.refresh_places()
        unusual = "/dépôt/Атлас <b>&/Notes & <i>files!"
        check(app.history.update("/") and app.history.update(unusual), "Unable to prepare special paths")
        start.refresh_recent()
        row, system = start.recent.get_children()
        label = row.get_child().get_children()[1]
        check(isinstance(label, Gtk.Label) and label.get_text() == unusual and not label.get_use_markup()
              and row.get_tooltip_text() == unusual and row.get_accessible().get_name() == unusual,
              "Recent path interpreted as markup or repeated")
        style = label.get_attributes()
        attrs = style.get_iterator()
        span = tuple(attrs.range())
        check(span == (0, len("/dépôt/Атлас <b>&/".encode())) and
              attrs.get(Pango.AttrType.FOREGROUND_ALPHA) is not None, f"Incorrect parent colour range {span}")
        root_label = system.get_child().get_children()[1]
        check(root_label.get_text() == "/" and not root_label.get_attributes(), "Root should stay in full ink")
        start.clear.clicked()
        for path in reversed(saved):
            check(app.history.update(path), "History write failed")
        start.refresh_recent()
        check(start.clear.get_visible() and len(start.recent.get_children()) == 4, "Missing recent rows")
        start.recent.get_children()[0].grab_focus()
        check(start.window.get_focus() == start.recent.get_children()[0], "Cannot focus recent row")
        start.browse.grab_focus()

        def resize(w, h, compact, name):
            start.window.move(0, 0)
            start.window.resize(w, h)
            settle(0.35)
            check(start.window.get_allocated_width() == w, "Welcome cannot shrink to requested width")
            left, right = [box.get_allocation() for box in start.body.get_children()]
            if compact:
                check(left.y + left.height <= right.y and left.x == right.x, "Welcome columns not stacked")
            else:
                check(left.x + left.width <= right.x and left.y == right.y, "Expected two columns")
            check(not start.brand.get_layout().is_ellipsized(), "Clipped application title")
            check(start.locations.get_allocated_height() > 0 and start.recent.get_allocated_height() > 0,
                  "A column disappeared")
            for path, row in zip(saved, start.recent.get_children()):
                label = row.get_child().get_children()[1]
                check(isinstance(label, Gtk.Label) and label.get_text() == path and
                      row.get_tooltip_text() == path and label.get_layout().get_line_count() == 1 and
                      label.get_ellipsize() == Pango.EllipsizeMode.MIDDLE, "Expected one plain recent path")
            check(label.get_layout().is_ellipsized(), "Long path should shorten in the middle")
            for button in (start.browse, start.clear):
                check(button.get_allocated_width() >= button.get_preferred_width().minimum_width,
                      "Welcome button was clipped")
            if shots:
                target = shots / "places"
                target.mkdir(parents=True, exist_ok=True)
                win = start.window.get_window()
                pix = Gdk.pixbuf_get_from_window(win, 0, 0, win.get_width(), win.get_height())
                pix.savev(str(target / f"{name}.png"), "png", [], [])

        settings = start.settings
        font = settings.get_property("gtk-font-name")
        dark = settings.get_property("gtk-application-prefer-dark-theme")
        settings.set_property("gtk-application-prefer-dark-theme", False)
        resize(756, 460, False, "day")
        settings.set_property("gtk-application-prefer-dark-theme", True)
        resize(756, 460, False, "night")
        resize(390, 720, True, "compact")
        settings.set_property("gtk-font-name", "Sans 16")
        resize(520, 760, True, "large")
        settings.set_property("gtk-font-name", font)
        settings.set_property("gtk-application-prefer-dark-theme", dark)
        resize(756, 460, False, "restored")
        start.home = str(home)
        start.refresh_places()
        for i in range(10):
            check(app.history.update(home / f"Old folder {i}"), "Cannot prepare overflow list")
        start.refresh_recent()
        rows = start.recent.get_children()
        check(len(rows) == 10, "Truncated history")
        until(lambda: rows[-1].get_allocated_height() > 1, "Recent rows were not laid out")
        rows[-1].grab_focus()
        scroll = start.recent.get_parent().get_parent().get_vadjustment()
        until(lambda: scroll.get_value() + scroll.get_page_size() >= scroll.get_upper() - 2,
              "Offscreen recent item cannot be focused")
        check(app.history.update(home / "Gone"), "Unable to populate offline row")
        start.refresh_recent()
        start.recent.get_children()[0].clicked()
        check(start.alert.get_visible() and app.welcome == start and not app.windows and
              not cli("status")["sessions"], "Stale folder launched a helper")
        start.clear.clicked()
        check(not app.history.read() and not start.clear.get_visible(), "Clear left entries")
        picker(root)
        check(start.window.get_focus() == start.browse and start.window.activate_focus(),
              "Open Folder unavailable on keyboard")
        until(lambda: not app.welcome, "Welcome still present after choosing a directory")

    def failed_view(origin):
        raise RuntimeError("Simulated WebKit startup error")

    def show_home(item):
        check(shortcut(item, Gdk.KEY_o), "Open shortcut failed")
        until(lambda: js(item.view, atlas.SWITCH_SAFE), "Home did not become available")
        check(not app.welcome, "Ctrl+O opened a separate welcome window")

    def press_return(window):
        # Gtk.test_widget_send_key can report success without delivering a key to WebKit.
        # Dispatch through GTK's normal focus routing on the private X display.
        display = window.get_display()
        keyboard = display.get_default_seat().get_keyboard()
        found, keys = Gdk.Keymap.get_for_display(display).get_entries_for_keyval(Gdk.KEY_Return)
        check(found and keys, "No Return key on the test display")
        for kind in (Gdk.EventType.KEY_PRESS, Gdk.EventType.KEY_RELEASE):
            event = Gdk.Event.new(kind)
            event.window = window.get_window()
            event.set_device(keyboard)
            event.keyval = Gdk.KEY_Return
            event.hardware_keycode = keys[0].keycode
            event.group = keys[0].group
            event.state = Gdk.ModifierType(0)
            event.time = Gdk.CURRENT_TIME
            Gtk.main_do_event(event)

    def activate(item, key):
        # A script click is deliberately inert. Focus the link of the current generation first.
        item.present()
        address = f"/.maior/places/{item.generation}/{key}"
        until(lambda: js(item.view, """(() => {
            const link = document.querySelector('#home-page a[data-place-action="%s"]');
            if (!link || link.pathname !== %s) return false;
            link.focus();
            return document.hasFocus() && document.activeElement === link;
        })()""" % (key, json.dumps(address))), f"Home command {key} not available")
        previous = item.generation
        press_return(item.window)
        until(lambda: item.generation > previous and not item.busy and not app.stopping,
              f"Home command {key} did not finish")

    def handover(item):
        native, original = item.window, item.current
        marked = cli("set", "add", "--tree", str(root), "./Build")
        check(marked["results"][0]["result"] == "added", "Cannot mark a generated directory")
        before, = cli("status")["sessions"]
        show_home(item)
        until(lambda: js(item.view, "document.querySelector('#home-page a[data-place-action=clear]')"),
              "Missing native history")
        generation = item.generation
        js(item.view, "document.querySelector('#home-page a[data-place-action=clear]').click()")
        settle()
        check(not item.busy and item.generation == generation and app.history.read() == [str(root)],
              "Synthetic click cleared native history")
        picker(None)
        activate(item, "browse")
        check(item.current is original and cli("status")["sessions"] == [before], "Cancel changed the map")
        activate(item, "recent/0")
        until(lambda: js(item.view, "document.querySelector('#app[data-home-open=false][data-sheet=disk]')"),
              "Current root did not return to Disk")
        check(item.current is original and item.window is native and app.windows == {item} and
              cli("status")["sessions"] == [before] and js(item.view, "performance.timeOrigin === window.startTime"),
              "Reopening the current folder from Home replaced the page or restarted the scan")
        show_home(item)
        with patch.object(atlas, "private_view", failed_view):
            picker(other)
            activate(item, "browse")
        until(lambda: js(item.view, "document.querySelector('#app[data-home-open=true] .home-message.is-error')"),
              "Failed replacement did not report an error in Home")
        check(item.current is original and not original.closed and cli("status")["sessions"] == [before],
              "Failed replacement lost the previous map")
        check(app.history.read() == [str(root)] and not errors, "Failure changed the history or raised a dialog")
        picker(other)
        activate(item, "browse")
        check(item.window is native and item.root == other and app.windows == {item} and original.closed,
              "A different root must replace the map in the same window")
        check(ready(other) is item and item.window.get_titlebar().get_subtitle() == str(other), "Stale root title")
        current, = cli("status")["sessions"]
        check(not current["delete_enabled"] and current["root_path"] == str(other), "Changed permissions")
        member, = cli("set", "list", "--tree", str(other))["members"]
        check(member["path"] == str(saved) and [k["path"] for k in member["kept"]] == [str(saved / "keep")],
              "Root B lost its stored exclusion or inherited A's review")
        check(app.history.read() == [str(other), str(root)], "Missing previous root")
        show_home(item)
        activate(item, "recent/1")
        check(ready(root) is item and item.window is native, "Returning through history opened a new window")
        restored, = cli("set", "list", "--tree", str(root))["members"]
        check(restored["path"] == str(root / "Build") and (root / "Build/map.o").is_file(),
              "Lost the previous root's stored mark")
        show_home(item)
        activate(item, "clear")
        check(not app.history.read() and cli("set", "list", "--tree", str(root))["members"] == [restored],
              "Clear changed the review")
        again = cli("open", ".", "--wait")
        until(lambda: js(item.view, "document.querySelector('#app').dataset.homeOpen !== 'true'"),
              "CLI focus did not dismiss Home")
        check(again["tree"] == before["tree"], "CLI did not raise the current root")

    def standalone(*args):
        with subprocess.Popen([launcher, *args], stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL) as process:
            try:
                if args:
                    until(lambda: cli("status")["sessions"], "Launcher did not start")
                else:
                    settle(1)
                    check(process.poll() is None and not cli("status")["sessions"], "Unexpected initial scan")
                process.terminate()
                public, _ = process.communicate(timeout=15)
                check(process.returncode == 0 and not public, "Unexpected launcher output or exit")
            finally:
                if process.poll() is None:
                    process.kill()
        check(not cli("status")["sessions"], "Launcher left a server")

    try:
        places()
        picker(None)
        check(atlas.choose_folder(None) is None and not cli("status")["sessions"], "Picker did not cancel")
        welcome_checks()
        a = ready(root)
        check(app.history.read() == [str(root)], "Selection missing in history")
        check(a.window.get_titlebar().get_subtitle() == str(root), "Wrong title")
        check(js(a.view, "devicePixelRatio >= " + os.environ["GDK_SCALE"]), "Wrong display scale")
        check(not shortcut(a, Gdk.KEY_k), "Map shortcut intercepted")
        page_key(a.view, "k", True)
        until(lambda: js(a.view, "!document.querySelector('#commands-root').hidden"), "Find failed")
        page_key(a.view, "Escape")
        until(lambda: js(a.view, "document.querySelector('#commands-root').hidden"), "Escape failed")
        menu = next(w for w in a.window.get_titlebar().get_children() if isinstance(w, Gtk.MenuButton))
        menu.get_popup().get_children()[1].activate()
        check(Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).wait_for_text() == str(root), "Wrong clipboard")
        if shots:
            pictures(a)
        before, = cli("status")["sessions"]
        check(before["review_enabled"] and not before["delete_enabled"], "Wrong permissions")
        check(js(a.view, "window.startTime = performance.timeOrigin"), "Page identity failed")
        a.view.load_uri("file:///does-not-exist")
        settle()
        check(js(a.view, "performance.timeOrigin === window.startTime"), "File URL opened")
        calls = []
        present = a.window.present
        a.window.present = lambda: (calls.append(True), present())
        again = cli("open", ".", "--wait")
        until(lambda: calls, "No focus on CLI reopen")
        check(again["tree"] == before["tree"] and again["scan_id"] == before["scan_id"], "Rescanned on focus")
        check(js(a.view, "performance.timeOrigin === window.startTime"), "Reloaded on focus")
        # A fresh launch starts at Places. Ctrl+O on the existing map opens its own Home in handover().
        app.show_welcome()
        start = app.welcome
        until(lambda: start.window.get_mapped(), "No startup Places window on reopen")
        recent, = start.recent.get_children()
        check(recent.get_tooltip_text() == str(root), "Wrong recent folder in Places")
        recent.clicked()
        until(lambda: not app.welcome and app.windows == {a} and not app.stopping and len(calls) == 2,
              "Places did not return focus to the existing owner")
        a.window.present = present
        check(app.history.read() == [str(root)] and cli("status")["sessions"] == [before] and
              js(a.view, "performance.timeOrigin === window.startTime"),
              "Reopening from Places replaced the map or duplicated history")
        handover(a)
        before, = cli("status")["sessions"]
        app.open(other)
        b = ready(other)
        check(not app.history.read(), "A direct launch entered the history")
        original_session = a.current
        show_home(a)
        picker(other)
        activate(a, "browse")
        check(a.current is original_session and not b.closed and app.windows == {a, b},
              "Reused root replaced another window")
        check((other / "sample").read_bytes() == b"other" and root.is_dir(), "Generated folders changed")
        check(len(cli("status")["sessions"]) == 2, "Missing second session")
        check(shortcut(b, Gdk.KEY_w), "Close shortcut failed")
        until(lambda: not app.stopping, "Second server did not stop")
        remaining, = cli("status")["sessions"]
        check(remaining["scan_id"] == before["scan_id"] and remaining["tree"] == before["tree"],
              "Closing B changed A")
        real_view = atlas.private_view
        atlas.private_view = failed_view
        app.show_welcome()
        app.welcome.open(other)
        until(lambda: app.welcome and app.welcome.alert.get_visible() and not app.stopping,
              "Failed view did not return to Places")
        check(not app.history.read() and app.windows == {a}, "Failed map entered history")
        shortcut(app.welcome, Gdk.KEY_w)
        app.open(other)
        until(lambda: errors and not app.stopping, "Failed view left a server")
        atlas.private_view = real_view
        check(errors == [atlas.HELPER_ERROR] and app.windows == {a}, "Failure escaped its own window")
        check(cli("status")["sessions"] == [remaining], "Failed view changed A")
        errors.clear()
        app.failed = False
        check(shortcut(a, Gdk.KEY_q), "Quit shortcut failed")
        until(lambda: not app.stopping, "Shutdown did not finish")
        check(not app.windows and not cli("status")["sessions"] and not app.failed, "Unclean shutdown")
        standalone()
        standalone("--", other)
        check(not app.history.read(), "Direct launch changed recent history")
        print("ok: Places, history, picker, WebKit map, Home handover, saved marks, scaling, focus, reuse, failure, shutdown")
    finally:
        app.quit()
        until(lambda: not app.stopping, "Helpers did not stop", 15)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    parser.add_argument("--shots", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--policy", action="store_true", help="Check Home links and handover without GTK or a helper")
    mode.add_argument("--headless", action="store_true")
    mode.add_argument("--xvfb", action="store_true")
    mode.add_argument("--window", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    launcher = args.launcher.resolve(strict=True)
    if args.window:
        window(launcher, args.shots)
        return
    with tempfile.TemporaryDirectory(prefix="maior-gtk-") as work:
        temp = Path(work).resolve()
        if args.policy:
            policy_checks(launcher, temp)
            return
        if args.headless:
            headless(launcher, temp, environment(temp))
            return
        for scale in (1, 2):
            folder = temp / str(scale)
            folder.mkdir()
            env = environment(folder)
            command = ["xvfb-run", "-a", "-s", f"-screen 0 {1600*scale}x{1000*scale}x24 -nolisten tcp",
                       "dbus-run-session", "--", sys.executable, "-IB", Path(__file__).resolve(), launcher, "--window"]
            if args.shots and scale == 1:
                command.extend(["--shots", args.shots.resolve()])
            subprocess.run(command, cwd=temp, env=env | dict(GDK_BACKEND="x11", GDK_SCALE=str(scale)), check=True)


if __name__ == "__main__":
    main()
