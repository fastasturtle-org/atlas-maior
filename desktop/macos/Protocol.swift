import Foundation

struct PageOrigin {
    let port: Int
    var address: String { "http://127.0.0.1:\(port)" }

    init?(startup: String) {
        guard let url = URL(string: startup), let port = url.port, (1...65535).contains(port),
              let fragment = url.fragment, fragment.hasPrefix("token="),
              startup == "http://127.0.0.1:\(port)/#\(fragment)" else { return nil }
        let value = fragment.dropFirst(6)
        guard (32...256).contains(value.utf8.count),
              value.utf8.allSatisfy({ (65...90).contains($0) || (97...122).contains($0) ||
                  (48...57).contains($0) || $0 == 45 || $0 == 95 }) else { return nil }
        self.port = port
    }

    func contains(_ url: URL) -> Bool {
        guard url.absoluteString.hasPrefix(address + "/"),
              let parts = URLComponents(url: url, resolvingAgainstBaseURL: false),
              parts.scheme == "http", parts.host == "127.0.0.1", parts.port == port,
              parts.user == nil, parts.password == nil, parts.percentEncodedPath == "/"
        else { return false }
        return (parts.queryItems ?? []).allSatisfy { $0.name == "theme" || $0.name == "colour" }
    }

    func windowTitle(for url: URL, root: String) -> String? {
        guard contains(url) else { return nil }
        // Even a malformed host route belongs to the SSH connection sheet.
        return url.fragment?.hasPrefix("@") == true ? "Atlas Maior — SSH" : "Atlas Maior — \(root)"
    }
}

struct PlacesSnapshot: Encodable {
    struct Entry: Encodable {
        enum Kind: String, Encodable { case home, drive, folder }
        let name: String
        let path: String
        let kind: Kind
    }

    enum Failure: String, Encodable { case open, clear }
    enum Action: Equatable { case browse, clear, open(String) }

    let generation: Int
    let places: [Entry]
    let recent: [Entry]
    let busy: Bool
    let error: Failure?

    func action(_ url: URL, from origin: PageOrigin) -> Action? {
        let prefix = "\(origin.address)/.maior/places/\(generation)/"
        let address = url.absoluteString
        guard !busy, generation > 0, address.hasPrefix(prefix) else { return nil }
        let suffix = address.dropFirst(prefix.count)
        if suffix == "browse" { return .browse }
        if suffix == "clear" { return .clear }
        let parts = suffix.split(separator: "/", omittingEmptySubsequences: false)
        guard parts.count == 2, let index = Int(parts[1]), String(index) == parts[1] else { return nil }
        switch parts[0] {
        case "place" where places.indices.contains(index): return .open(places[index].path)
        case "recent" where recent.indices.contains(index): return .open(recent[index].path)
        default: return nil
        }
    }
}

enum MapReadiness: String {
    case waiting, ready, failed

    init(pageValue: Any?) {
        self = MapReadiness(rawValue: pageValue as? String ?? "") ?? .waiting
    }
}

enum SessionEvent {
    case ready(String, URL, PageOrigin)
    case reused
    case focus
    case invalid

    static func parse(_ line: Data) -> SessionEvent {
        guard let fields = try? JSONDecoder().decode([String: String].self, from: line) else {
            return .invalid
        }
        if fields == ["event": "focus"] { return .focus }
        guard let root = fields["root_path"], root.hasPrefix("/"), !root.utf8.contains(0),
              let tree = fields["tree"], tree.utf8.count == 18, tree.hasPrefix("l-"),
              tree.dropFirst(2).allSatisfy({ $0.isHexDigit }) else { return .invalid }
        if fields["event"] == "reused", fields.count == 3 { return .reused }
        guard fields["event"] == "ready", fields.count == 4, let address = fields["url"],
              let origin = PageOrigin(startup: address), let url = URL(string: address)
        else { return .invalid }
        return .ready(root, url, origin)
    }
}

struct Folder {
    enum Source { case command, welcome }
    let path: String
    let source: Source

    init?(path: String, source: Source) {
        guard path.hasPrefix("/"), !path.utf8.contains(0) else { return nil }
        self.path = path
        self.source = source
    }

    var arguments: [String] {
        ["serve", "--desktop"] + (source == .welcome ? ["--allow-delete"] : []) + ["--", path]
    }
}
