import Foundation

enum PairingStore {
    static var destinationURL: URL {
        let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        return documents.appendingPathComponent("StikJIT/pairingFile.plist")
    }

    static func isPairingInstalled() -> Bool {
        FileManager.default.fileExists(atPath: destinationURL.path)
    }

    static func importPairingFile(from source: URL) throws {
        let secured = source.startAccessingSecurityScopedResource()
        defer {
            if secured {
                source.stopAccessingSecurityScopedResource()
            }
        }

        let data = try Data(contentsOf: source)
        let directory = destinationURL.deletingLastPathComponent()
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)

        let temporary = directory.appendingPathComponent(".pairingFile.tmp")
        try data.write(to: temporary, options: .atomic)
        _ = try FileManager.default.replaceItemAt(destinationURL, withItemAt: temporary)
    }

    static func removePairingFile() {
        try? FileManager.default.removeItem(at: destinationURL)
    }
}
