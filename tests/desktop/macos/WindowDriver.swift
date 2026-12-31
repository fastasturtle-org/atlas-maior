import AppKit
import WebKit

// Separate executable for tests/desktop/session_fixture.py. No driver
// command, JavaScript evaluation or test credential is built into the app.
@main
@MainActor
final class WindowDriver: NSObject, NSApplicationDelegate {
    private var windows: [String: MapWindow] = [:]
    private var failed = false
    private var cli: URL!
    private var home: URL!
    private var places: Welcome!

    static func main() {
        let app = NSApplication.shared
        let driver = WindowDriver()
        app.setActivationPolicy(.regular)
        app.delegate = driver
        withExtendedLifetime(driver) { app.run() }
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.activate()
        Task { await run() }
    }

    private func run() async {
        let env = ProcessInfo.processInfo.environment
        guard let executable = env["MAIOR_FIXTURE_CLI"], let folder = env["HOME"] else {
            NSApp.terminate(nil)
            return
        }
        cli = URL(fileURLWithPath: executable)
        home = URL(fileURLWithPath: folder, isDirectory: true).resolvingSymlinksInPath()
        guard home.lastPathComponent == "test home",
              home.deletingLastPathComponent().lastPathComponent.hasPrefix("maior-window-") else {
            NSApp.terminate(nil)
            return
        }
        let suite = "io.github.fastasturtle.atlasmaior.fixture." + UUID().uuidString
        guard let defaults = UserDefaults(suiteName: suite) else { NSApp.terminate(nil); return }
        places = Welcome(defaults: defaults, home: home.path)
        while let line = await Task.detached(operation: { readLine() }).value {
            guard let request = try? JSONDecoder().decode([String: String].self, from: Data(line.utf8))
            else { break }
            let ok = await handle(request)
            let answer = ok ? "{\"ok\":true}\n" : "{\"ok\":false}\n"
            FileHandle.standardOutput.write(Data(answer.utf8))
            if request["action"] == "exit" || (!ok && request["action"] != "cancel_scan") { break }
        }
        await closeAll()
        defaults.removePersistentDomain(forName: suite)
        NSApp.terminate(nil)
    }

    private func wait(_ condition: () async -> Bool) async -> Bool {
        let limit = Date().addingTimeInterval(10)
        while Date() < limit {
            if await condition() { return !failed }
            if failed { return false }
            try? await Task.sleep(nanoseconds: 50_000_000)
        }
        return false
    }

    private func check(_ window: MapWindow, _ script: String) async -> Bool {
        guard let page = window.page else { return false }
        let result = try? await page.evaluateJavaScript(script)
        return (result as? Bool) == true
    }

    private func closeAll() async {
        for window in windows.values { window.stop() }
        _ = await wait { self.windows.isEmpty }
    }

    private func handle(_ command: [String: String]) async -> Bool {
        guard let key = command["window"] else { return false }
        switch command["action"] {
        case "cancel_picker":
            let suite = "io.github.fastasturtle.atlasmaior.fixture." + UUID().uuidString
            guard let defaults = UserDefaults(suiteName: suite) else { return false }
            defer { defaults.removePersistentDomain(forName: suite) }
            let welcome = Welcome(defaults: defaults, home: home.path)
            guard welcome.recent.isEmpty else { return false }
            let window = welcome.window(choose: {}, open: { _ in })
            window.makeKeyAndOrderFront(nil)
            defer { window.close() }
            let panel = folderPicker()
            guard panel.accessoryView == nil, panel.canChooseDirectories, !panel.canChooseFiles else { return false }
            panel.directoryURL = home
            let cancelled = await withCheckedContinuation { result in
                panel.beginSheetModal(for: window) { response in result.resume(returning: response == .cancel) }
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { panel.cancel(nil) }
            }
            welcome.cancel()
            guard cancelled, window.isVisible else { return false }
            let places = Place.presets(home: welcome.home, volumes: [
                URL(fileURLWithPath: "/"), URL(fileURLWithPath: "/System/Volumes/Data"),
                URL(fileURLWithPath: "/Volumes/Backup Disk")
            ])
            guard places.map(\.path) == [welcome.home, "/", "/Volumes/Backup Disk"] else { return false }
            for broad in [welcome.home, "/"] {
                guard welcome.request(broad) == nil, welcome.pendingPath == broad else { return false }
                welcome.cancel()
                guard welcome.confirm() == nil else { return false }
                guard welcome.request(broad) == nil, let chosen = welcome.confirm(),
                      chosen.path == broad, chosen.source == .welcome, welcome.pendingPath == nil else { return false }
            }
            let path = home.appendingPathComponent("Example").path
            guard welcome.request(path)?.source == .welcome else { return false }
            welcome.remember(path)
            for i in 1...10 { welcome.remember(home.appendingPathComponent("folder-\(i)").path) }
            guard welcome.recent.count == 10, !welcome.recent.contains(path) else { return false }
            welcome.remember(path)
            welcome.remember(path)
            let restored = Welcome(defaults: defaults)
            guard restored.recent.first == path, restored.recent.filter({ $0 == path }).count == 1,
                  restored.request(path)?.source == .welcome else { return false }
            for path in ["/", "/Projects", "/Users/demo/日本", "/work/example [a](b)"] {
                let row = Place.recent(path)
                guard row.title == nil, String(row.pathLabel.characters) == path else { return false }
            }
            restored.clear()
            return Welcome(defaults: defaults).recent.isEmpty
        case "open":
            // Exercise a new map from the UI and one from an explicit CLI path.
            guard let path = command["root_path"],
                  let folder = Folder(path: path, source: key == "a" ? .welcome : .command),
                  URL(fileURLWithPath: path, isDirectory: true).resolvingSymlinksInPath()
                      .deletingLastPathComponent().path == home.deletingLastPathComponent().path,
                  windows[key] == nil else { return false }
            let window = MapWindow(welcome: places) { [weak self] failure in
                self?.windows.removeValue(forKey: key)
                if failure { self?.failed = true }
            }
            windows[key] = window
            window.start(folder, cli: cli)
            let loaded = await wait {
                guard window.root == path, window.window.isVisible, window.window.title.contains(path),
                      window.page?.configuration.websiteDataStore.isPersistent == false else { return false }
                return await self.check(window, """
                    document.querySelector('#app')?.dataset.tree === 'shown' &&
                    document.querySelector('.map-surface canvas')?.width > 10 &&
                    !location.href.includes('token=') && (window.fixtureLoaded = true)
                    """)
            }
            guard loaded, key == "a" else { return loaded }
            window.showHome()
            guard await wait({ await self.check(window, """
                document.querySelector('#app')?.dataset.switchSafe === 'true' &&
                !!document.querySelector('a[data-place-action="recent/0"]')
                """) }), await activate(window, "recent/0"), await wait({ await self.check(window, """
                document.querySelector('#app')?.dataset.homeOpen === 'false' && window.fixtureLoaded === true
                """) }) else { return false }
            window.showHome()
            return await wait { await self.check(window, """
                document.querySelector('#app')?.dataset.homeOpen === 'true' &&
                !!document.querySelector('a[data-place-action="browse"]') && window.fixtureLoaded === true
                """) }
        case "focus":
            guard let window = windows[key] else { return false }
            let raised = await wait {
                guard window.focusCount > 0, window.window.isVisible, window.window.isKeyWindow else { return false }
                return await self.check(window, """
                    window.fixtureLoaded === true && document.querySelector('#app')?.dataset.homeOpen !== 'true'
                    """)
            }
            guard raised else { return false }
            return await duplicate(window)
        case "close":
            guard let window = windows[key] else { return false }
            if key == "b", !(await switchFolder(window)) { return false }
            window.window.performClose(nil)
            return await wait { self.windows[key] == nil }
        case "cancel_scan", "cancel_larger_scan":
            guard let window = windows[key], let path = window.root else { return false }
            let count = command["action"] == "cancel_scan" ? 6000 : 24000
            return await cancelScan(window, path: path, count: count)
        case "exit":
            await closeAll()
            return !failed && windows.isEmpty
        default:
            return false
        }
    }

    // Send Return to the app's own focused link. A DOM click alone must never open a folder.
    private func activate(_ window: MapWindow, _ action: String) async -> Bool {
        guard let page = window.page, window.window.makeFirstResponder(page),
              await check(window, """
                (() => {
                  const link = document.querySelector('a[data-place-action="\(action)"]');
                  link?.focus();
                  window.fixtureSnapshot = null;
                  return !!link && document.activeElement === link;
                })()
                """) else { return false }
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            guard let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: [],
                                               timestamp: ProcessInfo.processInfo.systemUptime,
                                               windowNumber: window.window.windowNumber, context: nil,
                                               characters: "\r", charactersIgnoringModifiers: "\r",
                                               isARepeat: false, keyCode: 36) else { return false }
            window.window.sendEvent(event)
        }
        return true
    }

    private func switchFolder(_ window: MapWindow) async -> Bool {
        guard let other = windows["a"], let otherRoot = other.root, let original = window.page,
              places.recent == [otherRoot] else { return false }
        let windowNumber = window.window.windowNumber
        let target = home.appendingPathComponent("New map – 日本")
        // Foundation may shorten /private/var to /var. The CLI reports a physical path.
        func showsTarget() -> Bool {
            guard let root = window.root else { return false }
            return URL(fileURLWithPath: root).resolvingSymlinksInPath().path ==
                target.resolvingSymlinksInPath().path
        }
        do {
            try FileManager.default.createDirectory(at: target, withIntermediateDirectories: false)
            try Data("fixture".utf8).write(to: target.appendingPathComponent("file"))
        } catch { return false }
        places.remember(target.path)
        places.remember(home.appendingPathComponent("missing").path)
        guard await check(window, """
            (() => {
              window.addEventListener('maior:places', event => { window.fixtureSnapshot = event.detail; });
              return true;
            })()
            """) else { return false }
        window.showHome()
        guard await wait({ await self.check(window, """
            window.fixtureSnapshot?.recent.length === 3 &&
            document.querySelector('#app')?.dataset.switchSafe === 'true' &&
            !!document.querySelector('a[data-place-action="clear"]')
            """) }) else { return false }
        guard await check(window, """
            (() => { document.querySelector('a[data-place-action="clear"]').click(); return true; })()
            """) else { return false }
        try? await Task.sleep(nanoseconds: 200_000_000)
        guard places.recent.count == 3, window.page === original else { return false }

        guard await activate(window, "place/0"), await wait({ window.window.attachedSheet != nil }),
              places.pendingPath == home.path, let sheet = window.window.attachedSheet else { return false }
        window.window.endSheet(sheet)
        guard await wait({ await self.check(window, "window.fixtureSnapshot?.busy === false") }),
              places.pendingPath == nil, window.page === original else { return false }

        guard await activate(window, "recent/0"), await wait({ await self.check(window, """
            window.fixtureSnapshot?.error === 'open' && !window.fixtureSnapshot.busy && window.fixtureLoaded
            """) }), window.page === original else { return false }
        let before = other.focusCount
        guard await activate(window, "recent/2"), await wait({
            guard other.focusCount > before else { return false }
            return await self.check(window, "window.fixtureSnapshot?.busy === false && window.fixtureLoaded")
        }), window.page === original else { return false }

        window.raiseWindow()
        guard await wait({ window.window.isKeyWindow }), await activate(window, "recent/1"),
              await wait({
                guard showsTarget(), window.page !== original,
                      window.window.windowNumber == windowNumber, window.window.isVisible else { return false }
                return await self.check(window, """
                    document.querySelector('#app')?.dataset.homeState === 'ready' && !window.fixtureLoaded
                    """)
              }), places.recent.first == window.root else { return false }
        window.showHome()
        guard await wait({ await self.check(window, """
                document.querySelector('a[data-place-action="clear"]')?.closest('[inert]') === null
                """) }),
              await activate(window, "clear") else { return false }
        return await wait { self.places.recent.isEmpty && showsTarget() }
    }

    private func duplicate(_ window: MapWindow) async -> Bool {
        // Launch the real installed app too. Its helper must find our session,
        // deliver a second focus event and close the provisional app.
        guard let root = window.root else { return false }
        let count = window.focusCount
        let app = Process()
        app.executableURL = cli.deletingLastPathComponent().appendingPathComponent("AtlasMaior")
        app.arguments = ["--", root]
        app.standardInput = FileHandle.nullDevice
        app.standardOutput = FileHandle.nullDevice
        app.standardError = FileHandle.nullDevice
        do { try app.run() } catch { return false }
        let done = await wait { !app.isRunning && window.focusCount > count }
        guard done else {
            if app.isRunning { app.terminate() }
            return false
        }
        guard app.terminationStatus == 0 else { return false }
        return await check(window, "window.fixtureLoaded === true")
    }

    private func cancelScan(_ window: MapWindow, path: String, count: Int) async -> Bool {
        // A two-file tree may finish before the page learns the scan started.
        // Only add data inside a new directory in the shared disposable fixture.
        let root = URL(fileURLWithPath: path, isDirectory: true).resolvingSymlinksInPath()
        guard root.deletingLastPathComponent().path == home.deletingLastPathComponent().path,
              root.lastPathComponent.hasPrefix("Map A") else { return false }
        let work = root.appendingPathComponent(UUID().uuidString)
        do {
            try FileManager.default.createDirectory(at: work, withIntermediateDirectories: false)
            for i in 0..<count {
                try FileManager.default.createDirectory(at: work.appendingPathComponent("folder-\(i)"),
                                                        withIntermediateDirectories: false)
            }
        } catch { return false }
        guard await check(window, """
            (() => {
              const button = document.querySelector('#rescan');
              if (!button || button.disabled) return false;
              window.stopScanObserver?.disconnect();
              const observer = new MutationObserver(() => {
                const stop = document.querySelector('#title-block:not([hidden]) .tb-action:not([hidden]), #edition:not([hidden]) .edition-action:not([hidden])');
                if (!stop || stop.textContent !== 'Stop') return;
                observer.disconnect();
                stop.click();
              });
              window.stopScanObserver = observer;
              observer.observe(document.body, {subtree: true, childList: true, attributes: true});
              button.click();
              return true;
            })()
            """) else { return false }
        return await wait {
            await self.check(window, "document.querySelector('.edition-run')?.textContent === 'scan stopped' && window.fixtureLoaded === true")
        }
    }
}
