/*
 * Mosaic — application library store.
 * Copyright (C) 2025-2026 Mosaic contributors.
 *
 * This file is part of Mosaic and is licensed under the GNU AGPL-3.0-or-later.
 * See LICENSE for the complete license text.
 *
 * Module: Imported guest application metadata and bundle persistence.
 * Changelog: 2026-08-27 — Recover from non-writable developer-created storage.
 */

import Foundation

struct GuestApp: Identifiable, Codable, Equatable {
    let id: UUID
    var name: String
    var bundleIdentifier: String?
    var version: String?
    var executablePath: String
    var relativePath: String
    var importedAt: Date
    var lastLaunchAt: Date?

    var displayVersion: String {
        if let version, !version.isEmpty {
            return version
        }
        return "—"
    }
}

@MainActor
final class AppLibraryStore: ObservableObject {
    @Published private(set) var apps: [GuestApp] = []

    static var applicationsDirectory: URL {
        let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        let fileManager = FileManager.default
        let preferred = documents.appendingPathComponent("Applications", isDirectory: true)
        var isDirectory: ObjCBool = false
        if !fileManager.fileExists(atPath: preferred.path, isDirectory: &isDirectory) {
            try? fileManager.createDirectory(at: preferred, withIntermediateDirectories: true)
        }
        isDirectory = false
        _ = fileManager.fileExists(atPath: preferred.path, isDirectory: &isDirectory)
        if isDirectory.boolValue && fileManager.isWritableFile(atPath: preferred.path) {
            return preferred
        }

        let recovery = documents.appendingPathComponent("MosaicApplications", isDirectory: true)
        try? fileManager.createDirectory(at: recovery, withIntermediateDirectories: true)
        return recovery
    }

    private var indexURL: URL {
        Self.applicationsDirectory.appendingPathComponent(".library.json")
    }

    init() {
        load()
    }

    func importApp(from source: URL) throws -> GuestApp {
        let secured = source.startAccessingSecurityScopedResource()
        defer {
            if secured {
                source.stopAccessingSecurityScopedResource()
            }
        }

        guard FileManager.default.fileExists(atPath: source.path) else {
            throw LibraryError.bundleNotFound
        }

        let metadata = try readBundleMetadata(at: source)

        try FileManager.default.createDirectory(
            at: Self.applicationsDirectory,
            withIntermediateDirectories: true
        )

        let bundleName = source.lastPathComponent
        let destination = Self.applicationsDirectory.appendingPathComponent(bundleName)
        if FileManager.default.fileExists(atPath: destination.path) {
            try FileManager.default.removeItem(at: destination)
        }
        try FileManager.default.copyItem(at: source, to: destination)

        let app = GuestApp(
            id: UUID(),
            name: metadata.name,
            bundleIdentifier: metadata.bundleIdentifier,
            version: metadata.version,
            executablePath: metadata.executablePath,
            relativePath: bundleName,
            importedAt: Date(),
            lastLaunchAt: nil
        )
        apps.append(app)
        save()
        return app
    }

    func remove(_ app: GuestApp) {
        let bundleURL = Self.applicationsDirectory.appendingPathComponent(app.relativePath)
        try? FileManager.default.removeItem(at: bundleURL)
        apps.removeAll { $0.id == app.id }
        save()
    }

    func markLaunched(_ app: GuestApp) {
        guard let index = apps.firstIndex(where: { $0.id == app.id }) else {
            return
        }
        apps[index].lastLaunchAt = Date()
        save()
    }

    private func readBundleMetadata(at url: URL) throws -> (name: String, bundleIdentifier: String?, version: String?, executablePath: String) {
        let infoPlistURL = url.appendingPathComponent("Contents/Info.plist")
        guard let data = try? Data(contentsOf: infoPlistURL),
              let plist = try? PropertyListSerialization.propertyList(from: data, format: nil),
              let info = plist as? [String: Any] else {
            throw LibraryError.invalidMacOSBundle
        }

        guard let executableName = info["CFBundleExecutable"] as? String else {
            throw LibraryError.missingExecutable
        }

        let executablePath = "Contents/MacOS/\(executableName)"
        guard FileManager.default.fileExists(atPath: url.appendingPathComponent(executablePath).path) else {
            throw LibraryError.missingExecutable
        }

        let name = (info["CFBundleName"] as? String)
            ?? (info["CFBundleDisplayName"] as? String)
            ?? url.deletingPathExtension().lastPathComponent
        return (
            name: name,
            bundleIdentifier: info["CFBundleIdentifier"] as? String,
            version: info["CFBundleShortVersionString"] as? String,
            executablePath: executablePath
        )
    }

    private func load() {
        guard let data = try? Data(contentsOf: indexURL),
              let stored = try? JSONDecoder().decode([GuestApp].self, from: data) else {
            return
        }
        apps = stored
    }

    private func save() {
        do {
            try FileManager.default.createDirectory(
                at: Self.applicationsDirectory,
                withIntermediateDirectories: true
            )
            let encoder = JSONEncoder()
            encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
            encoder.dateEncodingStrategy = .iso8601
            let data = try encoder.encode(apps)
            try data.write(to: indexURL, options: .atomic)
        } catch {
            NSLog("AppLibraryStore save failed: \(error)")
        }
    }
}

enum LibraryError: LocalizedError {
    case bundleNotFound
    case invalidMacOSBundle
    case missingExecutable

    var errorDescription: String? {
        switch self {
        case .bundleNotFound:
            return "Il bundle selezionato non esiste o non è accessibile."
        case .invalidMacOSBundle:
            return "Non è un bundle applicazione macOS valido (manca Contents/Info.plist)."
        case .missingExecutable:
            return "Eseguibile principale mancante in Contents/MacOS."
        }
    }
}
