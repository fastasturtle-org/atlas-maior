import Foundation

@MainActor
final class Helper {
    private let child = Process()
    private let input = Pipe()
    private var stopping = false
    var running: Bool { !stopping && child.isRunning }

    static func sibling() -> URL? {
        guard let executable = Bundle.main.executableURL?.resolvingSymlinksInPath() else { return nil }
        let file = executable.deletingLastPathComponent().appendingPathComponent("maior")
        guard let info = try? file.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey]),
              info.isRegularFile == true, info.isSymbolicLink != true,
              FileManager.default.isExecutableFile(atPath: file.path) else { return nil }
        return file
    }

    func run(_ cli: URL, folder: Folder,
             event: @escaping @MainActor (SessionEvent) -> Void,
             ended: @escaping @MainActor () -> Void) throws {
        let output = Pipe()
        child.executableURL = cli
        child.arguments = folder.arguments
        child.standardInput = input
        child.standardOutput = output
        child.standardError = FileHandle.nullDevice
        try child.run()
        // A short-lived duplicate may exit before its reused line reaches
        // the main queue. Read to EOF and post the exit on the same queue.
        let reader = output.fileHandleForReading
        let process = child
        DispatchQueue.global(qos: .userInitiated).async {
            var line = Data()
            // A live helper keeps stdout open between events. Deliver each line
            // without waiting for a full buffer or EOF.
            read: while true {
                let data = reader.availableData
                if data.isEmpty { break }
                for byte in data {
                    if byte == 10 {
                        let message = SessionEvent.parse(line)
                        DispatchQueue.main.async { event(message) }
                        line.removeAll(keepingCapacity: true)
                    } else if line.count < 32768 {
                        line.append(byte)
                    } else {
                        DispatchQueue.main.async { event(.invalid) }
                        break read
                    }
                }
            }
            try? reader.close()
            process.waitUntilExit()
            DispatchQueue.main.async { ended() }
        }
    }

    func stop() {
        guard !stopping else { return }
        stopping = true
        try? input.fileHandleForWriting.close()
        let process = child
        DispatchQueue.main.asyncAfter(deadline: .now() + 5) {
            if process.isRunning { process.terminate() }
        }
    }
}
