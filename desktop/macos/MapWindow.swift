import AppKit
import WebKit

@MainActor
final class MapWindow: NSObject, NSWindowDelegate {
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 1160, height: 760),
                          styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
    private let welcome: Welcome
    private let onClose: (Bool) -> Void
    private var current: MapSession?
    private var opening: MapSession?
    // Keep retired helpers until their pipes drain and the child exits, including on Quit.
    private var sessions = Set<MapSession>()
    private var snapshot: PlacesSnapshot?
    private var choice: UUID?
    private var resumeWhenReady = false
    private var closing = false
    private var failed = false
    private(set) var focusCount = 0

    var root: String? { current?.root }
    var page: WKWebView? { current?.page }
    private var busy: Bool { choice != nil || opening != nil || sessions.count > 1 }

    init(welcome: Welcome, onClose: @escaping (Bool) -> Void) {
        self.welcome = welcome
        self.onClose = onClose
        super.init()
        window.delegate = self
        window.isReleasedWhenClosed = false
        window.isRestorable = false
        window.title = "Atlas Maior"
        window.contentMinSize = NSSize(width: 720, height: 480)
        window.center()
        for name in [NSWorkspace.didMountNotification, NSWorkspace.didUnmountNotification] {
            NSWorkspace.shared.notificationCenter.addObserver(self, selector: #selector(volumesChanged(_:)),
                                                               name: name, object: nil)
        }
    }

    func start(_ folder: Folder, cli: URL) {
        guard !closing, !busy else { return }
        let session = MapSession(owner: self, folder: folder, cli: cli)
        sessions.insert(session)
        opening = session
        session.start()
        DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self, weak session] in
            guard let self, let session, self.opening === session else { return }
            self.reject(session)
        }
    }

    func raiseWindow(requestedByCLI: Bool = false) {
        NSApp.unhide(nil)
        if window.isMiniaturized { window.deminiaturize(nil) }
        // Only an explicit CLI focus request should take focus from another app.
        if requestedByCLI { NSApp.activate(ignoringOtherApps: true) }
        else { NSApp.activate() }
        window.makeKeyAndOrderFront(nil)
    }

    func showHome() {
        guard !closing, let current, current.trusted, window.attachedSheet == nil else { return }
        raiseWindow()
        publish()
        current.page?.evaluateJavaScript(#"window.dispatchEvent(new Event("maior:home"))"#)
    }

    private func resume() {
        resumeWhenReady = true
        publish()
    }

    fileprivate func focus(_ session: MapSession) {
        guard !closing else { return }
        if session === opening { session.wantsFocus = true; return }
        guard session === current else { return }
        focusCount += 1
        cancelChoice()
        if let opening { reject(opening, reused: true) }
        resume()
        raiseWindow(requestedByCLI: true)
    }

    @objc private func volumesChanged(_ notification: Notification) { publish() }

    private func publish(error: PlacesSnapshot.Failure? = nil) {
        guard !closing, current?.trusted == true, let page else { return }
        let state = welcome.snapshot(generation: (snapshot?.generation ?? 0) + 1, busy: busy, error: error)
        guard let json = try? JSONEncoder().encode(state) else { return }
        snapshot = state
        page.callAsyncJavaScript(#"window.dispatchEvent(new CustomEvent("maior:places", {detail: JSON.parse(data)}))"#,
                                 arguments: ["data": String(decoding: json, as: UTF8.self)],
                                 in: nil, in: .page, completionHandler: nil)
        if !busy && resumeWhenReady {
            resumeWhenReady = false
            page.evaluateJavaScript(#"window.dispatchEvent(new Event("maior:resume"))"#)
        }
    }

    fileprivate func follow(_ url: URL, from source: MapSession) {
        guard !closing, !busy, current === source, source.trusted, let origin = source.origin,
              let snapshot, let action = snapshot.action(url, from: origin) else { return }
        Task { [weak self] in
            guard await source.consumeClick(url), let self, !self.closing, !self.busy,
                  source === self.current, source.trusted, self.window.attachedSheet == nil,
                  self.snapshot?.generation == snapshot.generation else { return }
            if action == .clear {
                self.welcome.clear()
                self.publish()
                return
            }
            let id = UUID()
            self.choice = id
            self.publish()
            if case .open(let path) = action {
                self.select(path, choice: id, from: source)
            } else {
                let panel = folderPicker()
                panel.beginSheetModal(for: self.window) { [weak self] result in
                    let url = result == .OK ? panel.url : nil
                    self?.select(url?.isFileURL == true ? url?.path : nil, choice: id, from: source)
                }
            }
        }
    }

    private func select(_ path: String?, choice id: UUID, from source: MapSession) {
        guard !closing, choice == id, source === current else { return }
        guard let path else { choice = nil; publish(); return }
        if path == source.root { choice = nil; resume(); return }
        welcome.review(path, on: window) { [weak self] folder in
            Task { [weak self] in
                let safe = await source.canSwitch()
                guard let self, self.choice == id, !self.closing, self.current === source else { return }
                self.choice = nil
                guard let folder, safe else { self.publish(); return }
                self.start(folder, cli: source.cli)
            }
        }
    }

    private func cancelChoice() {
        guard choice != nil else { return }
        choice = nil
        if let panel = window.attachedSheet as? NSOpenPanel { panel.cancel(nil) }
        else if let sheet = window.attachedSheet { window.endSheet(sheet) }
        welcome.cancel()
    }

    fileprivate func loaded(_ session: MapSession) {
        guard !closing else { return }
        if current === session {
            updateTitle()
            publish()
            return
        }
        guard opening === session else { return }
        guard let previous = current else { install(session); return }
        Task { [weak self] in
            while let self, self.opening === session, !self.closing {
                let state = await session.readiness()
                guard self.opening === session, !self.closing, self.current === previous else { return }
                switch state {
                case .failed:
                    self.reject(session)
                    return
                case .ready:
                    let safe = await previous.canSwitch()
                    guard self.opening === session, !self.closing, self.current === previous else { return }
                    if safe && previous.trusted && session.trusted { self.install(session) }
                    else { self.reject(session, reused: true) }
                    return
                case .waiting:
                    try? await Task.sleep(nanoseconds: 80_000_000)
                }
            }
        }
    }

    private func updateTitle() {
        guard let current, let root = current.root, let url = current.page?.url,
              let title = current.origin?.windowTitle(for: url, root: root) else { return }
        window.title = title
    }

    private func install(_ session: MapSession) {
        guard let root = session.root, let web = session.page, session.trusted else { reject(session); return }
        let previous = current
        current = session
        opening = nil
        updateTitle()
        window.contentView = web
        window.makeFirstResponder(web)
        if session.folder.source == .welcome { welcome.remember(root) }
        previous?.stop()
        if session.wantsFocus { focus(session); return }
        if previous == nil { raiseWindow() }
        publish()
    }

    fileprivate func reject(_ session: MapSession, reused: Bool = false) {
        guard !closing, current === session || opening === session else { return }
        guard current != nil, opening === session else { stop(failed: !reused); return }
        opening = nil
        session.stop()
        publish(error: reused ? nil : .open)
    }

    fileprivate func ended(_ session: MapSession) {
        sessions.remove(session)
        if closing {
            if sessions.isEmpty { finish() }
        } else if current === session || opening === session {
            reject(session)
        } else if !busy {
            publish(error: snapshot?.error)
        }
    }

    func stop(failed: Bool = false) {
        guard !closing else { return }
        closing = true
        self.failed = failed
        cancelChoice()
        for session in sessions { session.stop() }
        window.orderOut(nil)
        if sessions.isEmpty { finish() }
    }

    private func finish() {
        window.delegate = nil
        window.close()
        onClose(failed)
    }

    func windowWillClose(_ notification: Notification) { stop() }
}

@MainActor
private final class MapSession: NSObject, WKNavigationDelegate, WKUIDelegate {
    private weak var owner: MapWindow?
    let folder: Folder
    let cli: URL
    private let helper = Helper()
    private var initialURL: URL?
    private var loaded = false
    private(set) var root: String?
    private(set) var page: WKWebView?
    private(set) var origin: PageOrigin?
    var wantsFocus = false

    var trusted: Bool {
        guard loaded, helper.running, let url = page?.url else { return false }
        return origin?.contains(url) == true
    }

    init(owner: MapWindow, folder: Folder, cli: URL) {
        self.owner = owner
        self.folder = folder
        self.cli = cli
    }

    func start() {
        do {
            try helper.run(cli, folder: folder, event: { [weak self] event in
                self?.receive(event)
            }, ended: { [weak self] in
                guard let self else { return }
                self.owner?.ended(self)
            })
        } catch {
            owner?.ended(self)
        }
    }

    func stop() {
        initialURL = nil
        loaded = false
        page?.navigationDelegate = nil
        page?.uiDelegate = nil
        page?.stopLoading()
        helper.stop()
    }

    private func receive(_ event: SessionEvent) {
        guard let owner else { return }
        switch event {
        case .ready(let path, let url, let site) where root == nil && helper.running:
            root = path
            origin = site
            initialURL = url
            let config = WKWebViewConfiguration()
            config.websiteDataStore = .nonPersistent()
            config.preferences.javaScriptCanOpenWindowsAutomatically = false
            config.userContentController.addUserScript(WKUserScript(source: Self.clickScript,
                injectionTime: .atDocumentStart, forMainFrameOnly: true, in: .defaultClient))
            let frame = NSRect(origin: .zero, size: owner.window.contentLayoutRect.size)
            let web = WKWebView(frame: frame, configuration: config)
            web.navigationDelegate = self
            web.uiDelegate = self
            web.allowsBackForwardNavigationGestures = false
            page = web
            if web.load(URLRequest(url: url)) == nil { owner.reject(self) }
        case .focus where root != nil:
            owner.focus(self)
        case .reused where root == nil:
            owner.reject(self, reused: true)
        default:
            owner.reject(self)
        }
    }

    // WebKit can classify a scripted click as a link. Record real activations in a
    // separate script world so page scripts cannot forge or read this record.
    private static let clickScript = """
        window.addEventListener("click", event => {
          delete window.maiorClick;
          if (!event.isTrusted || event.button !== 0 || event.metaKey || event.ctrlKey ||
              event.shiftKey || event.altKey) return;
          const link = event.target.closest("a[data-place-action]");
          if (!link || link.hasAttribute("download")) return;
          const raw = link.getAttribute("href");
          if (raw !== link.pathname && raw !== link.href) return;
          window.maiorClick = { url: link.href, time: performance.now() };
        }, true);
        """

    func consumeClick(_ url: URL) async -> Bool {
        guard trusted, let page else { return false }
        let result = try? await page.callAsyncJavaScript("""
            const click = window.maiorClick;
            delete window.maiorClick;
            return !!click && click.url === target && performance.now() - click.time < 1500 &&
                   !!document.querySelector('#app[data-home-open="true"][data-switch-safe="true"]');
            """, arguments: ["target": url.absoluteString], contentWorld: .defaultClient)
        return result as? Bool == true
    }

    func canSwitch() async -> Bool {
        guard trusted, let page else { return false }
        let result = try? await page.evaluateJavaScript("""
            !!document.querySelector('#app[data-home-open="true"][data-switch-safe="true"]')
            """, contentWorld: .defaultClient)
        return result as? Bool == true
    }

    func readiness() async -> MapReadiness {
        guard trusted, let page else { return .waiting }
        let result = try? await page.evaluateJavaScript("""
            document.querySelector('#app')?.dataset.homeState
            """, contentWorld: .defaultClient)
        return MapReadiness(pageValue: result)
    }

    func webView(_ webView: WKWebView, didStartProvisionalNavigation navigation: WKNavigation!) {
        loaded = false
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        loaded = true
        if trusted { owner?.loaded(self) }
        else { owner?.reject(self) }
    }

    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction) async -> WKNavigationActionPolicy {
        guard !action.shouldPerformDownload, action.targetFrame?.isMainFrame == true,
              let url = action.request.url, let origin else { return .cancel }
        guard origin.contains(url) else {
            if action.navigationType == .linkActivated, action.request.httpMethod == "GET",
               action.sourceFrame.isMainFrame, action.sourceFrame.webView === webView,
               let source = action.sourceFrame.request.url, origin.contains(source) {
                owner?.follow(url, from: self)
            }
            return .cancel
        }
        if let initialURL {
            guard url == initialURL else { owner?.reject(self); return .cancel }
            self.initialURL = nil
        } else if url.fragment?.hasPrefix("token=") == true {
            return .cancel
        }
        return .allow
    }

    func webView(_ webView: WKWebView, decidePolicyFor response: WKNavigationResponse) async -> WKNavigationResponsePolicy {
        guard response.isForMainFrame, response.canShowMIMEType,
              let http = response.response as? HTTPURLResponse,
              let url = http.url, origin?.contains(url) == true, http.statusCode == 200,
              http.mimeType == "text/html", http.value(forHTTPHeaderField: "Content-Disposition") == nil
        else { return .cancel }
        return .allow
    }

    func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration,
                 for action: WKNavigationAction, windowFeatures: WKWindowFeatures) -> WKWebView? { nil }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!,
                 withError error: Error) {
        if (error as NSError).code != NSURLErrorCancelled { owner?.reject(self) }
    }

    func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: Error) {
        if (error as NSError).code != NSURLErrorCancelled { owner?.reject(self) }
    }

    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) { owner?.reject(self) }
}
