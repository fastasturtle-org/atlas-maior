import AppKit
import SwiftUI

@MainActor
final class Welcome: ObservableObject {
    private let defaults: UserDefaults
    private let key = "recentFolders"
    @Published private(set) var recent: [String]
    @Published private(set) var pendingPath: String?
    let home: String

    init(defaults: UserDefaults = .standard, home: String = FileManager.default.homeDirectoryForCurrentUser.path) {
        self.home = home
        self.defaults = defaults
        recent = defaults.stringArray(forKey: key) ?? []
    }

    func remember(_ path: String) {
        recent = [path] + recent.filter { $0 != path }.prefix(9)
        defaults.set(recent, forKey: key)
    }

    func clear() {
        recent = []
        defaults.removeObject(forKey: key)
    }

    func snapshot(generation: Int, busy: Bool, error: PlacesSnapshot.Failure?) -> PlacesSnapshot {
        let places = Place.presets(home: home, volumes: Place.mounted())
        func entry(_ place: Place) -> PlacesSnapshot.Entry {
            let kind: PlacesSnapshot.Entry.Kind = place.path == home ? .home : .drive
            return .init(name: place.title ?? place.path, path: place.path, kind: kind)
        }
        let history: [PlacesSnapshot.Entry] = recent.map { path in
            if let preset = places.first(where: { $0.path == path }) { return entry(preset) }
            let name = URL(fileURLWithPath: path, isDirectory: true).lastPathComponent
            return .init(name: name, path: path, kind: .folder)
        }
        return PlacesSnapshot(generation: generation, places: places.map(entry), recent: history,
                              busy: busy, error: error)
    }

    func cancel() {
        pendingPath = nil
    }

    // Only the explicit Scan action may advance a broad selection.
    func request(_ path: String) -> Folder? {
        if path == "/" || path == home {
            pendingPath = path
            return nil
        }
        defer { cancel() }
        return Folder(path: path, source: .welcome)
    }

    func confirm() -> Folder? {
        guard let path = pendingPath else { return nil }
        defer { cancel() }
        return Folder(path: path, source: .welcome)
    }

    func review(_ path: String, on parent: NSWindow, completion: @escaping (Folder?) -> Void) {
        if let folder = request(path) { completion(folder); return }
        guard pendingPath != nil else { completion(nil); return }
        var choice: Folder?
        let finish = { [weak parent] in
            guard let parent, let sheet = parent.attachedSheet else { return }
            parent.endSheet(sheet)
        }
        let sheet = window(choose: {}, open: { folder in
            choice = folder
            finish()
        }, back: finish)
        sheet.styleMask.remove([.closable, .miniaturizable])
        parent.beginSheet(sheet) { [weak self] _ in
            self?.cancel()
            completion(choice)
        }
    }

    func window(choose: @escaping () -> Void, open: @escaping (Folder) -> Void,
                back: (() -> Void)? = nil) -> NSWindow {
        let view = WelcomeView(model: self, choose: choose, open: open, back: back ?? cancel)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 736, height: 390),
                              styleMask: [.titled, .closable, .miniaturizable, .fullSizeContentView],
                              backing: .buffered, defer: false)
        window.title = "Atlas Maior"
        window.titleVisibility = .hidden
        window.titlebarAppearsTransparent = true
        window.isMovableByWindowBackground = true
        window.isReleasedWhenClosed = false
        window.isRestorable = false
        window.contentView = NSHostingView(rootView: view.ignoresSafeArea())
        window.center()
        return window
    }
}

@MainActor
func folderPicker() -> NSOpenPanel {
    let panel = NSOpenPanel()
    panel.title = "Open a folder in Atlas Maior"
    panel.prompt = "Open Map"
    panel.canChooseDirectories = true
    panel.canChooseFiles = false
    panel.canCreateDirectories = false
    panel.allowsMultipleSelection = false
    return panel
}

struct Place: Identifiable {
    let title: String?
    let path: String
    let symbol: String
    var id: String { path }

    static func recent(_ path: String) -> Place {
        Place(title: nil, path: path, symbol: path == "/" ? "internaldrive" : "folder")
    }

    // Keep the entire path in one label, with the final component in full ink.
    var pathLabel: AttributedString {
        var label = AttributedString(path)
        if path != "/", let slash = label.characters.lastIndex(of: "/") {
            label[...slash].foregroundColor = .secondary
        }
        return label
    }

    static func presets(home: String, volumes: [URL]) -> [Place] {
        var items = [Place(title: "Home", path: home, symbol: "house"),
                     Place(title: "System disk", path: "/", symbol: "internaldrive")]
        for url in volumes where url.path.hasPrefix("/Volumes/") {
            guard url.path != home, url.deletingLastPathComponent().path == "/Volumes" else { continue }
            items.append(Place(title: url.lastPathComponent, path: url.path, symbol: "externaldrive"))
        }
        return items
    }

    static func mounted() -> [URL] {
        let keys: Set<URLResourceKey> = [.volumeIsLocalKey]
        let urls = FileManager.default.mountedVolumeURLs(includingResourceValuesForKeys: Array(keys),
                                                        options: .skipHiddenVolumes) ?? []
        return urls.filter {
            $0.path.hasPrefix("/Volumes/") && (try? $0.resourceValues(forKeys: keys).volumeIsLocal) == true
        }
        .sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
    }
}

private struct WelcomeView: View {
    @ObservedObject var model: Welcome
    let choose: () -> Void
    let open: (Folder) -> Void
    let back: () -> Void
    @Environment(\.colorScheme) var scheme
    @State private var volumes: [URL] = []

    private var ink: Color { scheme == .dark ? Color(red: 0.96, green: 0.95, blue: 0.91)
                                            : Color(red: 0.15, green: 0.22, blue: 0.26) }
    private var paper: Color { scheme == .dark ? Color(red: 0.07, green: 0.12, blue: 0.16)
                                              : Color(red: 0.97, green: 0.96, blue: 0.92) }
    private var rule: Color { ink.opacity(0.35) }

    private var ship: NSImage? {
        let mark = scheme == .dark ? "atlas-maior-mark-night" : "atlas-maior-mark"
        return Bundle.main.url(forResource: mark, withExtension: "svg").flatMap(NSImage.init(contentsOf:))
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 12) {
                if let ship {
                    Image(nsImage: ship).resizable().frame(width: 56, height: 56).accessibilityHidden(true)
                }
                Text("Atlas Maior").font(.custom("Baskerville-Italic", size: 37))
                Spacer()
                if model.pendingPath == nil {
                    Button(action: choose) {
                        Label("Open Folder…", systemImage: "folder")
                            .padding(.horizontal, 18).frame(height: 37)
                            .foregroundStyle(paper)
                            .background(ink, in: RoundedRectangle(cornerRadius: 3))
                    }
                    .keyboardShortcut(.defaultAction)
                }
            }
            .frame(height: 88)
            Rectangle().fill(ink).frame(height: 1.5)
            if let path = model.pendingPath {
                access(path)
            } else {
                HStack(spacing: 0) {
                    column("I", "PLACES", places: Place.presets(home: model.home, volumes: volumes))
                        .padding(.trailing, 22)
                    Rectangle().fill(rule).frame(width: 1)
                    column("II", "RECENT FOLDERS", places: model.recent.map(Place.recent), recent: true)
                        .padding(.leading, 22)
                }
                .padding(.vertical, 16)
            }
        }
        .padding(.horizontal, 30)
        .padding(.top, 22)
        .padding(.bottom, 4)
        .buttonStyle(.plain)
        .font(.custom("AvenirNext-Medium", size: 15))
        .foregroundStyle(ink)
        .background(paper)
        .onAppear { volumes = Place.mounted() }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didMountNotification)) { _ in
            volumes = Place.mounted()
        }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didUnmountNotification)) { _ in
            volumes = Place.mounted()
        }
    }

    private func column(_ number: String, _ title: String, places: [Place], recent: Bool = false) -> some View {
        VStack(spacing: 0) {
            HStack(spacing: 10) {
                Text(number).font(.custom("Baskerville", size: 19))
                Text(title).font(.custom("AvenirNext-DemiBold", size: 12)).tracking(1.5)
                Spacer()
                if recent && !places.isEmpty {
                    Button("Clear", action: model.clear)
                        .font(.custom("AvenirNext-Medium", size: 13))
                        .help("Clear the list without changing any files")
                }
            }
            .frame(height: 34)
            Rectangle().fill(rule).frame(height: 1)
            if places.isEmpty {
                Text("Folders you open will appear here.")
                    .font(.custom("Baskerville-Italic", size: 18))
                    .foregroundStyle(ink.opacity(0.72))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.top, 20)
                Spacer()
            } else {
                ScrollView {
                    VStack(spacing: 0) {
                        ForEach(places) { place in
                            PlaceRow(place: place) {
                                if let folder = model.request(place.path) { open(folder) }
                            }
                            Rectangle().fill(ink.opacity(0.14)).frame(height: 1)
                        }
                    }
                }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }

    private func access(_ path: String) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Before scanning \(path == "/" ? "the system disk" : "Home")")
                .font(.custom("Baskerville", size: 27))
            Text("macOS may ask for access to protected folders or your media library during the scan. If you decline, the map will skip items the app can’t read.")
                .font(.custom("AvenirNext-Regular", size: 15))
            Text("You can review permissions in Privacy & Security first. If you change them, quit and reopen Atlas Maior.")
                .font(.custom("AvenirNext-Regular", size: 15))
            HStack(spacing: 18) {
                Button("Privacy & Security…") {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy") {
                        NSWorkspace.shared.open(url)
                    }
                }.underline()
                Spacer()
                Button("Back", action: back).keyboardShortcut(.cancelAction)
                Button {
                    if let folder = model.confirm() { open(folder) }
                } label: {
                    Text("Scan with current access")
                        .padding(.horizontal, 16).frame(height: 37)
                        .foregroundStyle(paper)
                        .background(ink, in: RoundedRectangle(cornerRadius: 3))
                }
            }.padding(.top, 12)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
    }
}

private struct PlaceRow: View {
    let place: Place
    let open: () -> Void
    @State private var hovered = false

    var body: some View {
        Button(action: open) {
            HStack(spacing: 12) {
                Image(systemName: place.symbol).font(.system(size: 18, weight: .light)).frame(width: 24)
                if let title = place.title {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(verbatim: title).font(.custom("Baskerville", size: 20))
                        Text(verbatim: place.path).font(.custom("AvenirNext-Regular", size: 12))
                            .opacity(0.75)
                    }
                    .lineLimit(1)
                    .truncationMode(.middle)
                } else {
                    Text(place.pathLabel)
                        .font(.custom("Baskerville", size: 18))
                        .lineLimit(1)
                        .truncationMode(.middle)
                }
                Spacer(minLength: 0)
                Image(systemName: "arrow.right").font(.system(size: 13)).opacity(hovered ? 1 : 0)
            }
            .padding(.horizontal, 8)
            .frame(height: place.title == nil ? 46 : 62)
            .contentShape(Rectangle())
            .background(.primary.opacity(hovered ? 0.065 : 0))
        }
        .onHover { hovered = $0 }
        .help(place.path)
    }
}
