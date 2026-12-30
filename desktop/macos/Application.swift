import AppKit

@main
@MainActor
final class Application: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private var map: MapWindow?
    private var quitting = false
    private let welcome = Welcome()
    private lazy var startWindow: NSWindow = {
        let window = welcome.window(choose: { [weak self] in self?.chooseFolder() },
                                    open: { [weak self] folder in self?.openSelection(folder) })
        window.delegate = self
        return window
    }()

    static func main() {
        let app = NSApplication.shared
        let delegate = Application()
        app.setActivationPolicy(.regular)
        app.delegate = delegate
        withExtendedLifetime(delegate) { app.run() }
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        installMenu()
        NSApp.activate()
        let args = Array(CommandLine.arguments.dropFirst())
        if args.isEmpty || (args.count == 1 && args[0].hasPrefix("-psn_")) {
            showWelcome()
        } else if args.count == 2, args[0] == "--", let folder = Folder(path: args[1], source: .command) {
            open(folder)
        } else {
            showFailure()
            quitIfEmpty()
        }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !flag {
            if let map { map.raiseWindow() }
            else { showWelcome() }
        }
        return true
    }

    private func showWelcome() {
        if startWindow.isMiniaturized { startWindow.deminiaturize(nil) }
        startWindow.makeKeyAndOrderFront(nil)
    }

    func windowWillClose(_ notification: Notification) {
        welcome.cancel()
        if map == nil { NSApp.terminate(nil) }
    }

    @objc private func openFolder(_ sender: Any?) {
        guard !quitting else { return }
        if let map { map.showHome() }
        else if startWindow.isKeyWindow, welcome.pendingPath == nil { chooseFolder() }
        else { showWelcome() }
    }

    private func chooseFolder() {
        guard !quitting, startWindow.attachedSheet == nil else { return }
        let panel = folderPicker()
        panel.beginSheetModal(for: startWindow) { [weak self] result in
            guard let self, result == .OK, let url = panel.url, url.isFileURL else {
                self?.welcome.cancel()
                return
            }
            if let folder = self.welcome.request(url.path) { self.openSelection(folder) }
        }
    }

    private func openSelection(_ folder: Folder) {
        guard !quitting, map == nil else { return }
        startWindow.orderOut(nil)
        open(folder)
    }

    private func open(_ folder: Folder) {
        let fromWelcome = folder.source == .welcome
        guard let cli = Helper.sibling() else {
            showFailure()
            if fromWelcome { showWelcome() }
            quitIfEmpty()
            return
        }
        let window = MapWindow(welcome: welcome) { [weak self] failed in
            guard let self else { return }
            self.map = nil
            if failed && !self.quitting {
                self.showFailure()
                if fromWelcome { self.showWelcome() }
            }
            self.quitIfEmpty()
        }
        map = window
        window.start(folder, cli: cli)
    }

    private func showFailure() {
        let alert = NSAlert()
        alert.messageText = "Atlas Maior couldn’t open the map."
        alert.informativeText = "Check access to the folder and that the application is installed in full."
        alert.runModal()
    }

    private func quitIfEmpty() {
        guard map == nil else { return }
        if quitting { NSApp.reply(toApplicationShouldTerminate: true) }
        else if !startWindow.isVisible && !startWindow.isMiniaturized { NSApp.terminate(nil) }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard let map else { return .terminateNow }
        quitting = true
        map.stop()
        return .terminateLater
    }

    private func installMenu() {
        let bar = NSMenu()
        func section(_ title: String) -> NSMenu {
            let item = NSMenuItem()
            let menu = NSMenu(title: title)
            item.submenu = menu
            bar.addItem(item)
            return menu
        }
        let app = section("Atlas Maior")
        app.addItem(withTitle: "About Atlas Maior", action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)), keyEquivalent: "")
        app.addItem(.separator())
        app.addItem(withTitle: "Quit Atlas Maior", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        let file = section("File")
        file.addItem(withTitle: "Open Folder…", action: #selector(openFolder(_:)), keyEquivalent: "o").target = self
        file.addItem(withTitle: "Close Window", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        let edit = section("Edit")
        for (title, action, key) in [("Undo", "undo:", "z"), ("Cut", "cut:", "x"),
                                     ("Copy", "copy:", "c"), ("Paste", "paste:", "v"),
                                     ("Select All", "selectAll:", "a")] {
            edit.addItem(withTitle: title, action: NSSelectorFromString(action), keyEquivalent: key)
        }
        NSApp.windowsMenu = section("Window")
        NSApp.mainMenu = bar
    }
}
