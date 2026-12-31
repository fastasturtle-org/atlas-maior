import Darwin
import Foundation

@main
struct PolicyTests {
    private static func fail(_ check: String, line: Int = #line) -> Never {
        FileHandle.standardError.write(Data("PolicyTests.swift:\(line): \(check)\n".utf8))
        exit(EXIT_FAILURE)
    }

    private static func check(_ condition: Bool, _ label: String, line: Int = #line) {
        if !condition { fail(label, line: line) }
    }

    private static func places(_ origin: PageOrigin, _ other: PageOrigin) {
        let name = "日本\")); window.bad = true; //\n<&\\"
        let path = "/tmp/" + name
        let entries = [PlacesSnapshot.Entry(name: "Home", path: "/Users/test", kind: .home),
                       PlacesSnapshot.Entry(name: "System disk", path: "/", kind: .drive)]
        let recent = [PlacesSnapshot.Entry(name: name, path: path, kind: .folder)]
        let snapshot = PlacesSnapshot(generation: 17, places: entries, recent: recent, busy: false, error: nil)
        let busy = PlacesSnapshot(generation: 17, places: entries, recent: recent, busy: true, error: .open)
        guard let json = try? JSONEncoder().encode(snapshot),
              let fields = try? JSONSerialization.jsonObject(with: json) as? [String: Any],
              let history = fields["recent"] as? [[String: String]],
              let places = fields["places"] as? [[String: String]] else { fail("Malformed Places snapshot") }
        check(fields["generation"] as? Int == 17 && fields["busy"] as? Bool == false && fields["error"] == nil,
              "Incorrect snapshot state")
        check(history == [["name": name, "path": path, "kind": "folder"]], "Display strings changed in transit")
        check(places.compactMap { $0["kind"] } == ["home", "drive"], "Place kinds or native order changed")

        let prefix = "/.maior/places/"
        let actions: [(String, PlacesSnapshot.Action)] = [
            ("browse", .browse), ("clear", .clear), ("place/0", .open("/Users/test")),
            ("place/1", .open("/")), ("recent/0", .open(path))
        ]
        for (link, expected) in actions {
            guard let url = URL(string: origin.address + prefix + "17/" + link) else { fail("Invalid link fixture") }
            check(snapshot.action(url, from: origin) == expected, "Wrong command for \(link)")
            check(!origin.contains(url), "Action allowed to navigate")
            check(snapshot.action(url, from: other) == nil, "Accepted another helper's link")
            check(busy.action(url, from: origin) == nil, "Accepted a command during handover")
        }
        let invalid = [
            "16/clear", "18/clear", "0/browse", "017/browse", "+17/browse", "%31%37/clear",
            "17/clear?", "17/browse#x", "17/browse/", "17/browse?path=/", "17//clear", "17/Clear",
            "17/place", "17/place/", "17/place/2", "17/place/+1", "17/place/%31", "17/place/00",
            "17/recent/-1", "17/recent/1", "17/recent/0#", "17/recent/0?x", "17/recent/0/",
            "17/recent/99999999999999999999999999", "17/recent//tmp", "17/open/%2F", "17/%63lear"
        ].map { origin.address + prefix + $0 } + [
            "https://127.0.0.1:23456" + prefix + "17/clear", "http://localhost:23456" + prefix + "17/clear",
            "http://x@127.0.0.1:23456" + prefix + "17/clear", origin.address + "/" + prefix + "17/clear",
            origin.address + "/.maior/Places/17/browse", origin.address + "/?next=" + prefix + "17/clear"
        ]
        for (index, raw) in invalid.enumerated() {
            guard let url = URL(string: raw) else { fail("Malformed command fixture \(index)") }
            check(snapshot.action(url, from: origin) == nil, "Invalid command accepted at case \(index)")
        }
    }

    static func main() {
        check(MapReadiness(pageValue: nil) == .waiting, "Missing page state")
        check(MapReadiness(pageValue: "waiting") == .waiting, "Pending page")
        check(MapReadiness(pageValue: "ready") == .ready, "Ready page")
        check(MapReadiness(pageValue: "failed") == .failed, "Failed first scan")
        check(MapReadiness(pageValue: true) == .waiting, "Unexpected page value")
        let server = "http://127.0.0.1:23456"
        let fragment = "#token=" + String(repeating: "x", count: 40)
        let start = server + "/" + fragment
        guard let origin = PageOrigin(startup: start),
              let folder = URL(string: server + "/#/folder"),
              let options = URL(string: server + "/?colour=age&theme=dark")
        else { fail("Malformed valid startup fixture") }
        check(origin.contains(folder), "Blocked an internal folder")
        check(origin.contains(options), "Blocked the page's view options")
        for suffix in ["/" + fragment, "/#/folder;2", "/?theme=light#;2", "/#/work%23@other"] {
            guard let url = URL(string: server + suffix) else { fail("Malformed local route") }
            check(origin.windowTitle(for: url, root: "/local") == "Atlas Maior — /local", "Wrong local title")
        }
        for suffix in ["/#@h-0123456789/", "/?colour=age#@h-0123456789/private;2", "/#@invalid"] {
            guard let url = URL(string: server + suffix) else { fail("Malformed SSH route") }
            check(origin.windowTitle(for: url, root: "/local") == "Atlas Maior — SSH", "Wrong SSH title")
        }

        // Each helper chooses a free port. It becomes fixed only after ready.
        let otherServer = "http://127.0.0.1:23455/"
        guard let other = PageOrigin(startup: otherServer + fragment), let otherPage = URL(string: otherServer)
        else { fail("A second helper could not use another free port") }
        check(other.contains(otherPage), "Second helper could not load its own map")
        check(!origin.contains(otherPage) && !other.contains(folder), "Navigation crossed session ports")
        check(origin.windowTitle(for: otherPage, root: "/local") == nil, "Untrusted page changed the title")
        places(origin, other)

        let denied = ["https://127.0.0.1:23456/", "http://localhost:23456/", "file:///tmp/test",
                      "http://user@127.0.0.1:23456/", "http://127.0.0.1:23456@other.invalid/",
                      server + "/page", server + "/?token=x"]
        for (index, raw) in denied.enumerated() {
            guard let url = URL(string: raw) else { fail("Malformed navigation fixture \(index)") }
            check(!origin.contains(url), "Unexpected navigation allowed at case \(index)")
            check(PageOrigin(startup: raw + fragment) == nil, "Unexpected startup allowed at case \(index)")
        }
        let invalid = [server + "/", server + "/#token=x", start + "&y", start + "/",
                       "http://127.0.0.1:0/" + fragment, "http://127.0.0.1:70000/" + fragment,
                       server + "/?theme=light" + fragment]
        for (index, raw) in invalid.enumerated() {
            check(PageOrigin(startup: raw) == nil, "Invalid startup accepted at case \(index)")
        }
        let ready = #"{"tree":"l-0123456789abcdef","root_path":"/tmp/demo","event":"ready","url":"\#(start)"}"#
        let reused = #"{"tree":"l-0123456789abcdef","root_path":"/tmp/demo","event":"reused"}"#
        guard case .ready(let root, let url, _) = SessionEvent.parse(Data(ready.utf8)),
              root == "/tmp/demo", url.absoluteString == start else { fail("Invalid ready event") }
        guard case .reused = SessionEvent.parse(Data(reused.utf8)) else { fail("Invalid reused event") }
        guard case .focus = SessionEvent.parse(Data(#"{"event":"focus"}"#.utf8)) else { fail("Invalid focus event") }
        guard case .invalid = SessionEvent.parse(Data(#"{"event":"ready"}"#.utf8)) else { fail("Accepted incomplete event") }
        let path = "/tmp/demo folder – 日本"
        check(Folder(path: path, source: .command)?.arguments == ["serve", "--desktop", "--", path], "Command launch enabled removal")
        check(Folder(path: path, source: .welcome)?.arguments == ["serve", "--desktop", "--allow-delete", "--", path],
              "Missing native confirmation mode")
        check(Folder(path: "relative", source: .welcome) == nil, "Accepted relative folder")
        print("ok: launch arguments, events, navigation and Home commands")
    }
}
