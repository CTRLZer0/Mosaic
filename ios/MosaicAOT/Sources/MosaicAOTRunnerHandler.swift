/*
 * Mosaic — isolated Apple guest runner extension
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: loads prepared Apple guest images and provides their process ABI bridge.
 * Changelog:
 * - 2026-09-02 — run the guest entry point on a dedicated 64 MB guarded stack.
 * - 2026-09-02 — install an alternate signal stack so guest overflows stay loggable.
 * - 2026-09-02 — record the faulting PC and the address-space limit in guest crash logs.
 * - 2026-09-01 — reuse LC_MAIN when a prepared guest does not export a `main` symbol.
 * - 2026-09-01 — clear runner-side symbol probe errors before entering guest code.
 * - 2026-08-29 — validate/forward guest argv and remove universal Chromium diagnostic flags.
 * - 2026-08-29 — wipe private runner state per generation and terminate after terminal response.
 * - 2026-08-29 — bind requests and transport environment to the signed slot identity/generation.
 * - 2026-08-30 — persist guest stdout/stderr directly so abort() cannot drop the log.
 */

import Darwin
import Foundation
import MachO

@_silgen_name("mosaicSandboxFreezeEnvironment")
private func mosaicSandboxFreezeEnvironment() -> Int32

@_silgen_name("MosaicRunnerInstallGuestMainBundle")
private func MosaicRunnerInstallGuestMainBundle(_ bundlePath: UnsafePointer<CChar>) -> Int32

@_silgen_name("MosaicAOTInstallGuestCFBundle")
private func MosaicAOTInstallGuestCFBundle(_ bundlePath: UnsafePointer<CChar>) -> Int32

@_silgen_name("MosaicAOTResolveGuestEntryPoint")
private func MosaicAOTResolveGuestEntryPoint(
    _ imagePath: UnsafePointer<CChar>
) -> UnsafeMutableRawPointer?

@_silgen_name("MosaicRunnerActivateNativeRuntimeBridge")
private func MosaicRunnerActivateNativeRuntimeBridge()

@_silgen_name("MosaicRunnerShutdownNativeRuntimeBridge")
private func MosaicRunnerShutdownNativeRuntimeBridge()

@_silgen_name("MosaicLegacy32RunPreparedGuest")
private func MosaicLegacy32RunPreparedGuest(
    _ bundlePath: UnsafePointer<CChar>,
    _ artifactPath: UnsafePointer<CChar>,
    _ carrierPath: UnsafePointer<CChar>,
    _ mainGuestPath: UnsafePointer<CChar>,
    _ argc: Int32,
    _ argv: UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
    _ errorBuffer: UnsafeMutablePointer<CChar>?,
    _ errorCapacity: Int
) -> Int32

nonisolated(unsafe) private var mosaicCrashLogFD: Int32 = -1
nonisolated(unsafe) private var mosaicCrashOld: [Int32: UnsafeMutableRawPointer] = [:]
private let mosaicCrashSignals: [Int32] = [SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP]
private let mosaicMaxGuestArgumentCount = 256
private let mosaicMaxGuestArgumentLength = 16 * 1024
private let mosaicMaxGuestArgumentBytes = 128 * 1024
private let mosaicCrashFrameCapacity: Int32 = 64
private let mosaicVFSAppGroupIdentifier = "group.dev.mosaic.vfs"
private let mosaicLegacy32CarrierRelativePath = ".MosaicRuntime/guest-aot32.dylib"
nonisolated(unsafe) private let mosaicCrashFrameStorage: UnsafeMutablePointer<UnsafeMutableRawPointer?> = {
    let storage = UnsafeMutablePointer<UnsafeMutableRawPointer?>.allocate(capacity: 64)
    storage.initialize(repeating: nil, count: 64)
    return storage
}()

private let mosaicCrashHandler: @convention(c) (Int32) -> Void = { signal in
    let fd = mosaicCrashLogFD
    if fd >= 0 {
        let message: StaticString
        switch signal {
        case SIGSEGV: message = "[MosaicRunner] guest fatal signal: SIGSEGV\n"
        case SIGBUS: message = "[MosaicRunner] guest fatal signal: SIGBUS\n"
        case SIGABRT: message = "[MosaicRunner] guest fatal signal: SIGABRT\n"
        case SIGILL: message = "[MosaicRunner] guest fatal signal: SIGILL\n"
        case SIGFPE: message = "[MosaicRunner] guest fatal signal: SIGFPE\n"
        case SIGTRAP: message = "[MosaicRunner] guest fatal signal: SIGTRAP\n"
        default: message = "[MosaicRunner] guest fatal signal: unknown\n"
        }
        message.withUTF8Buffer { bytes in
            if let base = bytes.baseAddress { _ = write(fd, base, bytes.count) }
        }
        let stackHeader: StaticString = "[MosaicRunner] crash backtrace:\n"
        stackHeader.withUTF8Buffer { bytes in
            if let base = bytes.baseAddress { _ = write(fd, base, bytes.count) }
        }
        let frameCount = backtrace(mosaicCrashFrameStorage, mosaicCrashFrameCapacity)
        if frameCount > 0 { backtrace_symbols_fd(mosaicCrashFrameStorage, frameCount, fd) }
        _ = fsync(fd)
    }
    _exit(128 + signal)
}

private final class MainThreadProbe: @unchecked Sendable {
    private let lock = NSLock()
    private var tickCount = 0
    private var stopped = false

    var count: Int {
        lock.lock()
        defer { lock.unlock() }
        return tickCount
    }

    func arm(period: TimeInterval) {
        DispatchQueue.main.asyncAfter(deadline: .now() + period) { [weak self] in
            guard let self else { return }
            guard !self.isStopped() else { return }
            self.lock.lock()
            self.tickCount += 1
            self.lock.unlock()
            self.arm(period: period)
        }
    }

    private func isStopped() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return stopped
    }

    func stop() {
        lock.lock()
        stopped = true
        lock.unlock()
    }
}

private func mosaicCanonicalPath(_ path: String) -> String {
    var storage = [CChar](repeating: 0, count: Int(PATH_MAX))
    let resolved: String? = storage.withUnsafeMutableBufferPointer { buffer in
        guard let base = buffer.baseAddress else { return nil }
        return path.withCString { source in
            guard realpath(source, base) != nil else { return nil }
            return String(cString: base)
        }
    }
    return resolved ?? URL(fileURLWithPath: path).standardizedFileURL.path
}

private func mosaicRuntimeAliasNormalizedPath(_ path: String) -> String {
    let standardized = URL(fileURLWithPath: path).standardizedFileURL.path
    if standardized == "/private/var" { return "/var" }
    if standardized.hasPrefix("/private/var/") {
        return String(standardized.dropFirst("/private".count))
    }
    if standardized == "/private/tmp" { return "/tmp" }
    if standardized.hasPrefix("/private/tmp/") {
        return String(standardized.dropFirst("/private".count))
    }
    return standardized
}

private func mosaicSandboxError(_ message: String) -> NSError {
    NSError(domain: "MosaicAOTSandbox", code: 1,
            userInfo: [NSLocalizedDescriptionKey: message])
}

private func mosaicSafeSandboxEntryID(_ value: Any?) -> String? {
    guard let value = value as? String, !value.isEmpty, value.utf8.count <= 160 else { return nil }
    let allowed = CharacterSet(charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
    guard value.unicodeScalars.allSatisfy({ allowed.contains($0) }) else { return nil }
    return value
}

private func mosaicPath(_ path: String, isWithin root: String) -> Bool {
    path == root || path.hasPrefix(root.hasSuffix("/") ? root : root + "/")
}

private func mosaicCreateAnchoredDirectory(_ url: URL, parent: URL) throws -> URL {
    var parentInfo = stat()
    guard lstat(parent.path, &parentInfo) == 0,
          (parentInfo.st_mode & mode_t(S_IFMT)) == mode_t(S_IFDIR)
    else { throw mosaicSandboxError("Sandbox parent is not a real directory: \(parent.path)") }
    let canonicalParent = mosaicCanonicalPath(parent.path)
    var info = stat()
    if lstat(url.path, &info) != 0 {
        guard errno == ENOENT else {
            throw mosaicSandboxError("Cannot inspect sandbox root: \(url.path)")
        }
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: false)
    }
    guard lstat(url.path, &info) == 0,
          (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFDIR)
    else { throw mosaicSandboxError("Sandbox root is not a real directory: \(url.path)") }
    let canonicalChild = mosaicCanonicalPath(url.path)
    guard mosaicPath(canonicalChild, isWithin: canonicalParent), canonicalChild != canonicalParent else {
        throw mosaicSandboxError("Sandbox root escaped its parent: \(url.path)")
    }
    return URL(fileURLWithPath: canonicalChild, isDirectory: true)
}

private func mosaicHexPath(_ path: String) -> String {
    path.utf8.map { String(format: "%02x", $0) }.joined()
}

private func mosaicResolveSandboxCapabilityResource(
    _ logical: String, vfsRoot: URL,
    guestHome: String, dataRoot: URL,
    guestCache: String, cacheRoot: URL,
    guestTemp: String, tempRoot: URL
) -> (String, Bool)? {
    let logicalComponents = (logical as NSString).pathComponents
    guard logical.hasPrefix("/"), logical.utf8.count <= 4096,
          !logicalComponents.contains(".."), !logicalComponents.contains(".")
    else { return nil }
    func alias(_ guest: String, _ native: URL) -> String? {
        guard mosaicPath(logical, isWithin: guest) else { return nil }
        let suffix = String(logical.dropFirst(guest.count))
        return native.path + suffix
    }
    if let value = alias(guestCache, cacheRoot) { return (value, false) }
    if let value = alias(guestHome, dataRoot) { return (value, false) }
    if let value = alias(guestTemp, tempRoot) { return (value, false) }
    for nativePrefix in ["/System", "/usr/lib", "/dev", "/private/etc"] {
        if mosaicPath(logical, isWithin: nativePrefix) { return (logical, false) }
    }
    return (vfsRoot.appendingPathComponent(String(logical.dropFirst())).path, true)
}

private func mosaicCompileSandboxCapabilities(
    _ raw: Any?, vfsRoot: URL,
    guestHome: String, dataRoot: URL,
    guestCache: String, cacheRoot: URL,
    guestTemp: String, tempRoot: URL
) -> String {
    guard let entries = raw as? [[String: String]], entries.count <= 128 else { return "" }
    let allowedOperations: Set<String> = ["read", "metadata", "write", "create", "mkdir", "chmod"]
    let canonicalVFS = mosaicCanonicalPath(vfsRoot.path)
    var records: [String] = []
    for entry in entries {
        guard let operation = entry["operation"], allowedOperations.contains(operation),
              let resource = entry["resource"],
              let scope = entry["scope"], scope == "exact" || scope == "subtree",
              let resolved = mosaicResolveSandboxCapabilityResource(
                resource, vfsRoot: vfsRoot,
                guestHome: guestHome, dataRoot: dataRoot,
                guestCache: guestCache, cacheRoot: cacheRoot,
                guestTemp: guestTemp, tempRoot: tempRoot)
        else { continue }
        var lexicalInfo = stat()
        guard lstat(resolved.0, &lexicalInfo) == 0,
              (lexicalInfo.st_mode & mode_t(S_IFMT)) != mode_t(S_IFLNK)
        else { continue } // non-existing/symlink resources remain brokered.
        let canonical = mosaicCanonicalPath(resolved.0)
        if resolved.1 && !mosaicPath(canonical, isWithin: canonicalVFS) { continue }
        var anchor = stat()
        guard lstat(canonical, &anchor) == 0 else { continue }
        if scope == "subtree" && (anchor.st_mode & mode_t(S_IFMT)) != mode_t(S_IFDIR) { continue }
        let scopeCode = scope == "subtree" ? "t" : "e"
        records.append("\(operation),\(scopeCode),\(UInt64(anchor.st_dev)),\(UInt64(anchor.st_ino)),\(mosaicHexPath(canonical))")
    }
    return records.joined(separator: ";")
}

private func mosaicLCMainEntryPoint(
    from imageHeader: UnsafePointer<mach_header>,
    slide: Int
) -> (UnsafeMutableRawPointer, UInt64)? {
    var resolved: UnsafeMutableRawPointer?
    var requestedStackSize: UInt64 = 0
    let status = mosaicGuestResolveLCMain(
        imageHeader, slide, &resolved, nil, &requestedStackSize
    )
    guard status == 0, let resolved else { return nil }
    return (resolved, requestedStackSize)
}

private func mosaicLoadedGuestImage(executablePath: String) -> (UnsafePointer<mach_header>, Int)? {
    let canonicalTarget = mosaicCanonicalPath(executablePath)
    let normalizedTarget = mosaicRuntimeAliasNormalizedPath(executablePath)
    for index in 0..<_dyld_image_count() {
        guard let imageName = _dyld_get_image_name(index),
              let imageHeader = _dyld_get_image_header(index)
        else { continue }
        let loadedPath = String(cString: imageName)
        let sameImage = mosaicCanonicalPath(loadedPath) == canonicalTarget ||
            mosaicRuntimeAliasNormalizedPath(loadedPath) == normalizedTarget
        guard sameImage else { continue }
        return (imageHeader, _dyld_get_image_vmaddr_slide(index))
    }
    return nil
}

private func mosaicResidentMemoryMB() -> UInt64 {
    var info = mach_task_basic_info()
    var count = mach_msg_type_number_t(
        MemoryLayout<mach_task_basic_info>.size / MemoryLayout<natural_t>.size
    )
    let result = withUnsafeMutablePointer(to: &info) { pointer in
        pointer.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
            task_info(mach_task_self_, task_flavor_t(MACH_TASK_BASIC_INFO), $0, &count)
        }
    }
    guard result == KERN_SUCCESS else { return 0 }
    return UInt64(info.resident_size) / (1024 * 1024)
}

final class MosaicAOTRunnerHandler: NSObject, NSExtensionRequestHandling {
    private var loadedCompatibilityBundles: [Bundle] = []

    func beginRequest(with context: NSExtensionContext) {
        guard let identity = MosaicRunnerSlotIdentity.current() else {
            context.cancelRequest(withError: runnerError(
                "Runner non isolato: questa build non possiede una identità Slot0…Slot3 valida."
            ))
            return
        }
        guard
            let item = context.inputItems.first as? NSExtensionItem,
            let request = item.userInfo,
            let generation = identity.validate(request: request),
            let requestID = request["requestID"] as? String,
            let sourceBundlePath = request["guestBundlePath"] as? String,
            let bundleCacheKey = request["bundleCacheKey"] as? String,
            let executableRelativePath = request["executableRelativePath"] as? String,
            let groupURL = FileManager.default.containerURL(
                forSecurityApplicationGroupIdentifier: identity.appGroupIdentifier
            )
        else {
            context.cancelRequest(withError: runnerError(
                "Richiesta runner non valida o non appartenente a questa slot/generazione."
            ))
            return
        }

        let responseURL = groupURL
            .appendingPathComponent("MosaicRunner/responses", isDirectory: true)
            .appendingPathComponent("\(requestID).plist")
        let startedAt = Date()
        let legacy32Guest = executableRelativePath == mosaicLegacy32CarrierRelativePath
        let nativeMobileGuest = !legacy32Guest && !executableRelativePath.hasPrefix("Contents/MacOS/")
        let appleMobileGuest = nativeMobileGuest || legacy32Guest
        let guestKind = legacy32Guest ? "legacy32" : (nativeMobileGuest ? "uikit" : "macos")

        do {
            let guestArguments = try validatedGuestArguments(request: request)
            guard let sandboxMode = request["sandboxMode"] as? String,
                  ["disabled", "audit", "compatible", "strict"].contains(sandboxMode),
                  let sandboxViolationAction = request["sandboxViolationAction"] as? String,
                  ["ask", "deny", "allow-audit"].contains(sandboxViolationAction) else {
                throw runnerError("Configurazione sandbox host non valida.")
            }
            let permissionDirectory = groupURL
                .appendingPathComponent("MosaicRunner/requests", isDirectory: true)
                .appendingPathComponent(requestID, isDirectory: true)
                .appendingPathComponent("permissions", isDirectory: true)
            let terminalRequest = request["terminal"] as? [String: NSNumber]
            let terminalColumns = terminalRequest?["columns"]?.uint32Value ?? 0
            let terminalRows = terminalRequest?["rows"]?.uint32Value ?? 0
            let terminalEnabled = terminalColumns > 0 && terminalColumns <= 1000 &&
                terminalRows > 0 && terminalRows <= 1000
            // The app-group is host-sanitized after confirmed termination, but
            // the extension also has a private container invisible to the host.
            // Purge it before every accepted generation so cached guest images,
            // files and marker state can never cross application leases.
            try resetPrivateGenerationState(generation: generation, nativeMobileGuest: appleMobileGuest)
            let outputFD = try prepareOutput(groupURL: groupURL, requestID: requestID)
            defer { close(outputFD) }
            try writeProgress(
                phase: "staging",
                message: legacy32Guest
                    ? "Preparazione dell'app ARM32 full-AOT nel runner isolato…"
                    : (nativeMobileGuest
                        ? "Preparazione dell'app iOS/iPadOS nel runner isolato…"
                        : "Preparazione del guest nel runner isolato…"),
                startedAt: startedAt,
                to: responseURL
            )
            let executableURL = try stageBundle(
                sourceBundlePath: sourceBundlePath,
                groupURL: groupURL,
                cacheKey: bundleCacheKey,
                executableRelativePath: executableRelativePath,
                nativeMobileGuest: appleMobileGuest
            )
            let guestBundleURL: URL
            if legacy32Guest {
                guestBundleURL = executableURL
                    .deletingLastPathComponent() // .MosaicRuntime
                    .deletingLastPathComponent() // Guest.app
            } else if nativeMobileGuest {
                guestBundleURL = executableURL.deletingLastPathComponent()
            } else {
                guestBundleURL = executableURL
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
            }
            let runnerBundleURL = Bundle.main.bundleURL

            if appleMobileGuest {
                try configureNativeMobileDataContainer(for: guestBundleURL)
                let installedFoundation = guestBundleURL.path.withCString {
                    MosaicRunnerInstallGuestMainBundle($0)
                }
                guard installedFoundation != 0 else {
                    throw runnerError("Impossibile installare il bundle iOS/iPadOS come main bundle Foundation.")
                }
                let installedCoreFoundation = guestBundleURL.path.withCString {
                    MosaicAOTInstallGuestCFBundle($0)
                }
                guard installedCoreFoundation != 0 else {
                    throw runnerError("Impossibile installare il bundle iOS/iPadOS come main bundle CoreFoundation.")
                }
            }

            try writeProgress(
                phase: "dlopen",
                message: legacy32Guest
                    ? "Firma accettata; preparazione del carrier AArch64 immutabile…"
                    : (nativeMobileGuest
                        ? "Firma accettata; caricamento dell'app nativa con dyld…"
                        : "Firma accettata; caricamento Mach-O con dyld…"),
                startedAt: startedAt,
                to: responseURL
            )
            let runGuest: () throws -> Int32 = {
                var effectiveGuestArguments = guestArguments
                if let guestEnvironment = request["guestEnvironment"] as? [String: String] {
                    for (key, value) in guestEnvironment {
                        setenv(key, value, 1)
                    }
                }

                // The host is the authority for Mosaic's optional guest sandbox.
                // Disabled remains the product default, but an explicit Strict/Compatible/Audit
                // selection must reach the runner unchanged. Freeze below makes this immutable
                // before any guest constructor executes.
                setenv("MOSAIC_SANDBOX_ENABLED", sandboxMode == "disabled" ? "0" : "1", 1)
                setenv("MOSAIC_SANDBOX_MODE", sandboxMode, 1)
                setenv("MOSAIC_SANDBOX_VIOLATION_ACTION", sandboxViolationAction, 1)
                setenv("MOSAIC_SANDBOX_PERMISSION_DIRECTORY", permissionDirectory.path, 1)
                setenv("MOSAIC_SANDBOX_TRANSPORT_ID", requestID, 1)

                setenv("MOSAIC_RUNNER_APP_GROUP", identity.appGroupIdentifier, 1)
                // Native runner transports (surfaces, runtime I/O, PTY control) live
                // in this app-group container and must never be remapped through the
                // guest VFS once the POSIX compatibility facade is active.
                setenv("MOSAIC_RUNNER_APP_GROUP_PATH", groupURL.path, 1)
                setenv("MOSAIC_RUNNER_SLOT", String(identity.slotIndex), 1)
                setenv("MOSAIC_RUNNER_GENERATION", String(generation), 1)
                setenv("MOSAIC_RUNNER_RESPONSE_PATH", responseURL.path, 1)
                let requestedGuestExecutableIdentity = request["guestExecutableIdentity"] as? String
                let guestExecutableIdentity: String
                if let value = requestedGuestExecutableIdentity,
                   !value.isEmpty, value.utf8.count <= 4096, value.hasPrefix("/"),
                   !value.utf8.contains(0),
                   !value.split(separator: "/", omittingEmptySubsequences: true).contains(".."),
                   !value.split(separator: "/", omittingEmptySubsequences: true).contains(".") {
                    guestExecutableIdentity = value
                } else {
                    guestExecutableIdentity = executableURL.path
                }
                setenv("MOSAIC_GUEST_EXECUTABLE_PATH", guestExecutableIdentity, 1)
                let guestBundleURL = executableURL
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                setenv("MOSAIC_GUEST_BUNDLE_PATH", guestBundleURL.path, 1)
                setenv("MOSAIC_GUEST_KIND", guestKind, 1)
                setenv("MOSAIC_GUEST_FRAME_KEY", requestID, 1)

                // Give graphical macOS guests the same stable Mosaic VFS namespace
                // already used by the terminal. The runner has the VFS app-group
                // entitlement, so /Files, /Shared and /AppData resolve directly to
                // persistent storage instead of its generation-private container.
                if let vfsContainer = FileManager.default.containerURL(
                    forSecurityApplicationGroupIdentifier: "group.dev.mosaic.vfs"
                ) {
                    let vfsRoot = vfsContainer.appendingPathComponent("MosaicVFS", isDirectory: true)
                    let usernameMarker = vfsRoot.appendingPathComponent(".mosaic/guest-username")
                    let storedUsername = (try? String(contentsOf: usernameMarker, encoding: .utf8))?
                        .trimmingCharacters(in: .whitespacesAndNewlines) ?? "admin"
                    let allowedUsername = storedUsername.unicodeScalars.filter { scalar in
                        CharacterSet.alphanumerics.contains(scalar) || ".-_".unicodeScalars.contains(scalar)
                    }
                    let sanitizedUsername = String(String.UnicodeScalarView(allowedUsername)).prefix(32)
                    let guestUsername = sanitizedUsername.isEmpty ? "admin" : String(sanitizedUsername)
                    let guestHomePath = "/Users/\(guestUsername)"
                    let guestCachePath = guestHomePath + "/Library/Caches"
                    let guestTmpPath = "/tmp"
                    // Audit must be observational only: it must not move HOME/TMPDIR or otherwise
                    // change guest filesystem semantics. Compatible/Strict opt into per-app isolation.
                    let sandboxActive = sandboxMode == "compatible" || sandboxMode == "strict"
                    let managedEntryID = mosaicSafeSandboxEntryID(request["sandboxEntryID"])
                    if request["sandboxEntryID"] != nil && managedEntryID == nil {
                        throw mosaicSandboxError("Invalid sandbox library entry identity.")
                    }

                    let guestHome: URL
                    let guestTmp: URL
                    let guestCacheNative: URL?
                    if sandboxActive {
                        // Keep the existing VFS layout and entitlement model intact. Mosaic only
                        // adds a tenancy boundary inside /AppData; iOS continues to sandbox the
                        // runner from the rest of the device filesystem.
                        let appDataRoot = try mosaicCreateAnchoredDirectory(
                            vfsRoot.appendingPathComponent("AppData", isDirectory: true),
                            parent: vfsRoot
                        )
                        setenv("MOSAIC_SANDBOX_APPDATA_ROOT", appDataRoot.path, 1)
                        let privateRoot: URL
                        if let managedEntryID {
                            privateRoot = try mosaicCreateAnchoredDirectory(
                                appDataRoot.appendingPathComponent(managedEntryID, isDirectory: true),
                                parent: appDataRoot
                            )
                            setenv("MOSAIC_SANDBOX_OWN_APPDATA_ROOT", privateRoot.path, 1)
                        } else {
                            unsetenv("MOSAIC_SANDBOX_OWN_APPDATA_ROOT")
                            guard let safeRequestID = mosaicSafeSandboxEntryID(requestID) else {
                                throw mosaicSandboxError("Invalid generation transport identity.")
                            }
                            let runnerRoot = try mosaicCreateAnchoredDirectory(
                                groupURL.appendingPathComponent("MosaicRunner", isDirectory: true),
                                parent: groupURL
                            )
                            let ephemeralRoot = try mosaicCreateAnchoredDirectory(
                                runnerRoot.appendingPathComponent("EphemeralAppData", isDirectory: true),
                                parent: runnerRoot
                            )
                            privateRoot = try mosaicCreateAnchoredDirectory(
                                ephemeralRoot.appendingPathComponent(safeRequestID, isDirectory: true),
                                parent: ephemeralRoot
                            )
                        }
                        guestHome = try mosaicCreateAnchoredDirectory(
                            privateRoot.appendingPathComponent("Data", isDirectory: true),
                            parent: privateRoot
                        )
                        let cacheRoot = try mosaicCreateAnchoredDirectory(
                            privateRoot.appendingPathComponent("Cache", isDirectory: true),
                            parent: privateRoot
                        )
                        guestTmp = try mosaicCreateAnchoredDirectory(
                            privateRoot.appendingPathComponent("Temp", isDirectory: true),
                            parent: privateRoot
                        )
                        guestCacheNative = cacheRoot
                        try FileManager.default.createDirectory(
                            at: guestHome.appendingPathComponent("Library", isDirectory: true),
                            withIntermediateDirectories: true
                        )
                        setenv("MOSAIC_SANDBOX_DATA_ROOT", guestHome.path, 1)
                        setenv("MOSAIC_SANDBOX_CACHE_ROOT", cacheRoot.path, 1)
                        setenv("MOSAIC_SANDBOX_TEMP_ROOT", guestTmp.path, 1)
                        setenv("MOSAIC_GUEST_CACHE", guestCachePath, 1)
                        setenv("MOSAIC_GUEST_CACHE_NATIVE", cacheRoot.path, 1)
                        let compiledCapabilities = mosaicCompileSandboxCapabilities(
                            request["sandboxCapabilities"], vfsRoot: vfsRoot,
                            guestHome: guestHomePath, dataRoot: guestHome,
                            guestCache: guestCachePath, cacheRoot: cacheRoot,
                            guestTemp: guestTmpPath, tempRoot: guestTmp
                        )
                        setenv("MOSAIC_SANDBOX_CAPABILITIES_V1", compiledCapabilities, 1)
                    } else {
                        guestHome = vfsRoot.appendingPathComponent(
                            String(guestHomePath.dropFirst()), isDirectory: true
                        )
                        guestTmp = vfsRoot.appendingPathComponent("private/tmp", isDirectory: true)
                        guestCacheNative = nil
                        try FileManager.default.createDirectory(
                            at: guestHome, withIntermediateDirectories: true
                        )
                        try FileManager.default.createDirectory(
                            at: guestTmp, withIntermediateDirectories: true
                        )
                        unsetenv("MOSAIC_SANDBOX_DATA_ROOT")
                        unsetenv("MOSAIC_SANDBOX_CACHE_ROOT")
                        unsetenv("MOSAIC_SANDBOX_TEMP_ROOT")
                        unsetenv("MOSAIC_SANDBOX_APPDATA_ROOT")
                        unsetenv("MOSAIC_SANDBOX_OWN_APPDATA_ROOT")
                        unsetenv("MOSAIC_GUEST_CACHE")
                        unsetenv("MOSAIC_GUEST_CACHE_NATIVE")
                        unsetenv("MOSAIC_SANDBOX_CAPABILITIES_V1")
                    }

                    setenv("MOSAIC_GUEST_ROOT", vfsRoot.path, 1)
                    setenv("MOSAIC_CLI_ROOT", vfsRoot.path, 1) // legacy provider ABI alias
                    setenv("MOSAIC_GUEST_STANDARD_VFS", "1", 1)
                    setenv("MOSAIC_VFS", "1", 1)
                    setenv("MOSAIC_VFS_MOUNT", "/", 1)
                    setenv("MOSAIC_GUEST_HOME", guestHomePath, 1)
                    setenv("MOSAIC_GUEST_HOME_NATIVE", guestHome.path, 1)
                    setenv("MOSAIC_GUEST_TMPDIR", guestTmpPath, 1)
                    setenv("USER", guestUsername, 1)
                    setenv("LOGNAME", guestUsername, 1)
                    setenv("PWD", guestHomePath, 1)
                    // Foundation and SourceKit may bypass interposed POSIX entry
                    // points. Keep HOME/TMPDIR on the same per-entry backing roots
                    // used by the POSIX facade whenever Mosaic's sandbox is active.
                    setenv("HOME", guestHome.path, 1)
                    setenv("TMPDIR", guestTmp.path + "/", 1)

                    // Non-Apple TLS stacks cannot enumerate iPadOS trust anchors.
                    // The host publishes its signed PEM snapshot under /Files.
                    // Preserve an explicit guest override, otherwise expose the
                    // stable VFS path understood by common Rust/Node/Python tools.
                    let guestCABundle = "/Files/.mosaic/ssl/ca-bundle.pem"
                    for key in [
                        "SSL_CERT_FILE", "CODEX_CA_CERTIFICATE", "NODE_EXTRA_CA_CERTS",
                        "REQUESTS_CA_BUNDLE", "CURL_CA_BUNDLE", "GIT_SSL_CAINFO"
                    ] where getenv(key) == nil {
                        setenv(key, guestCABundle, 1)
                    }

                    let canonicalNativeVFSRoot = vfsRoot
                        .resolvingSymlinksInPath()
                        .standardizedFileURL.path
                    func nativeVFSPath(for argument: String) -> String? {
                        func privateAlias(_ guestPrefix: String, _ nativeRoot: URL) -> String? {
                            guard sandboxActive, mosaicPath(argument, isWithin: guestPrefix) else { return nil }
                            return nativeRoot.path + String(argument.dropFirst(guestPrefix.count))
                        }
                        if let cacheRoot = guestCacheNative,
                           let value = privateAlias(guestCachePath, cacheRoot) { return value }
                        if let value = privateAlias(guestHomePath, guestHome) { return value }
                        if let value = privateAlias(guestTmpPath, guestTmp) { return value }
                        if sandboxActive, mosaicPath(argument, isWithin: "/private/tmp") {
                            return guestTmp.path + String(argument.dropFirst("/private/tmp".count))
                        }

                        // Internal launcher arguments may already be native App Group
                        // paths. In particular, CLI invocation contexts live below
                        // MosaicVFS/tmp and therefore begin with /private/var/... on
                        // iOS. Never reinterpret those as the guest's /private tree.
                        if argument.hasPrefix("/") {
                            let canonicalArgument = URL(fileURLWithPath: argument)
                                .resolvingSymlinksInPath()
                                .standardizedFileURL.path
                            if canonicalArgument == canonicalNativeVFSRoot ||
                               canonicalArgument.hasPrefix(canonicalNativeVFSRoot + "/") {
                                return argument
                            }
                        }

                        let roots = [
                            "/Applications", "/Files", "/Shared", "/AppData", "/Users",
                            "/Library", "/private", "/usr/local", "/opt", "/home",
                            "/tmp", "/var", "/etc", "/Volumes", "/mnt"
                        ]
                        let isVFSPath = argument == "/" || roots.contains { root in
                            argument == root || argument.hasPrefix(root + "/")
                        }
                        guard isVFSPath else { return nil }
                        if argument == "/" { return vfsRoot.path }
                        return vfsRoot.appendingPathComponent(
                            String(argument.dropFirst()), isDirectory: false
                        ).path
                    }
                    effectiveGuestArguments = guestArguments.map { argument in
                        nativeVFSPath(for: argument) ?? argument
                    }
                    let launchDocuments = guestArguments.compactMap(nativeVFSPath(for:))
                    if !launchDocuments.isEmpty {
                        setenv(
                            "MOSAIC_GUEST_OPEN_DOCUMENTS",
                            launchDocuments.joined(separator: "\n"),
                            1
                        )
                    } else {
                        unsetenv("MOSAIC_GUEST_OPEN_DOCUMENTS")
                    }
                }

                if getenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM") == nil {
                    setenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1", 1)
                }
                setenv("QT_DEBUG_PLUGINS", "1", 1)
                setenv("QT_LOGGING_RULES", "qt.qpa.*=true", 1)

                let openglShimPath = runnerBundleURL
                    .appendingPathComponent("Frameworks/MC.framework/MC").path
                setenv("MOSAIC_OPENGL_SHIM_PATH", openglShimPath, 1)
                let runnerFrameworksPath = runnerBundleURL
                    .appendingPathComponent("Frameworks", isDirectory: true).path
                setenv("MOSAIC_RUNNER_FRAMEWORKS_PATH", runnerFrameworksPath, 1)

                let previousWorkingDirectory = FileManager.default.currentDirectoryPath
                let guestWorkingDirectory = getenv("MOSAIC_GUEST_HOME_NATIVE").map { String(cString: $0) }
                    ?? executableURL.deletingLastPathComponent().path
                guard FileManager.default.changeCurrentDirectoryPath(guestWorkingDirectory) else {
                    throw self.runnerError(
                        "Impossibile impostare la directory del guest: \(guestWorkingDirectory)"
                    )
                }
                defer { _ = FileManager.default.changeCurrentDirectoryPath(previousWorkingDirectory) }

                let argumentStrings = [executableURL.path] + effectiveGuestArguments
                var arguments: [UnsafeMutablePointer<CChar>?] = []
                arguments.reserveCapacity(argumentStrings.count + 1)
                for value in argumentStrings {
                    guard let duplicated = strdup(value) else {
                        for argument in arguments { free(argument) }
                        throw self.runnerError("Memoria insufficiente durante la preparazione di argv.")
                    }
                    arguments.append(duplicated)
                }
                defer {
                    for argument in arguments { free(argument) }
                }
                arguments.append(nil)
                let argc = Int32(argumentStrings.count)

                return try arguments.withUnsafeMutableBufferPointer { argumentBuffer in
                    try self.captureOutput(to: outputFD) {
                    // JIT is diagnostic-only for the App Extension runner. A stale or
                    // accidental `jitProbe` request must never block normal guest startup.
                    let jitProbeRequested =
                        request["jitProbe"] as? Bool == true &&
                        request["jitDiagnosticAllowed"] as? Bool == true
                    let jitExternalRelay = jitProbeRequested &&
                        request["jitRelay"] as? String == "external"
                    try? self.writeProgress(
                        phase: jitProbeRequested ? "jit-wait" : "running",
                        message: jitProbeRequested
                            ? (jitExternalRelay
                                ? "Runner isolato; attesa relay LLDB esterno…"
                                : "Runner isolato; attesa sessione StikJIT…")
                            : "Runner isolato; caricamento del guest…",
                        startedAt: startedAt,
                        to: responseURL,
                        extra: jitProbeRequested ? ["runnerPID": Int(getpid())] : [:]
                    )

                    let loadedShims: [String]
                    if legacy32Guest {
                        loadedShims = ["Legacy32[AOT]", "UIKit[bridge]", "WindowBackend[shared]"]
                    } else if nativeMobileGuest {
                        loadedShims = ["UIKit[native]", "WindowBackend[shared]"]
                    } else {
                        loadedShims = self.installCompatibilityShims()
                    }
                    let prelude = "[MosaicRunner] slot=\(identity.slotIndex) generation=\(generation) mode=\(guestKind) cwd=\(guestWorkingDirectory) shim=\(loadedShims.joined(separator: ","))\n"
                    prelude.withCString { bytes in
                        _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                    }

                    if jitProbeRequested {
                        let controlDirectory = groupURL
                            .appendingPathComponent("MosaicRunner/requests", isDirectory: true)
                            .appendingPathComponent(requestID, isDirectory: true)
                        let armedURL = controlDirectory.appendingPathComponent("jit-armed")
                        let resultURL = controlDirectory.appendingPathComponent("jit-result")
                        let waiting = "[MosaicJITProbe] WAIT pid=\(getpid()) protocol=stikjit-universal\n"
                        waiting.withCString { bytes in
                            _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                        }
                        _ = fsync(STDOUT_FILENO)

                        let jitDeadline = Date().addingTimeInterval(45.0)
                        if jitExternalRelay {
                            while mosaicGuestDebuggerAttached() == 0 {
                                guard Date() < jitDeadline else {
                                    throw self.runnerError("Timeout durante l'attach LLDB alla runner.")
                                }
                                usleep(100_000)
                            }
                            let attached = "[MosaicJITProbe] DEBUGGER attached pid=\(getpid()) relay=external\n"
                            attached.withCString { bytes in
                                _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                            }
                            _ = fsync(STDOUT_FILENO)
                        } else {
                            while !FileManager.default.fileExists(atPath: armedURL.path) {
                                if let result = try? String(contentsOf: resultURL, encoding: .utf8),
                                   result.hasPrefix("error:") {
                                    throw self.runnerError("StikJIT: \(result.trimmingCharacters(in: .whitespacesAndNewlines))")
                                }
                                guard Date() < jitDeadline else {
                                    throw self.runnerError("Timeout durante l'attach StikJIT alla runner.")
                                }
                                usleep(100_000)
                            }
                        }

                        var stage: Int32 = 0
                        var systemError: Int32 = 0
                        let probeResult = jitExternalRelay
                            ? mosaicGuestProbeDebuggerAllocatedCode(&stage, &systemError)
                            : mosaicGuestProbeDynamicCode(&stage, &systemError)
                        mosaicGuestJIT26Detach()
                        let outcome = probeResult == 42 ? "PASS" : "FAIL"
                        let probe = "[MosaicJITProbe] \(outcome) result=\(probeResult) stage=\(stage) errno=\(systemError)\n"
                        probe.withCString { bytes in
                            _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                        }
                        _ = fsync(STDOUT_FILENO)
                        if probeResult != 42 {
                            throw self.runnerError(
                                "Sonda JIT fallita allo stage \(stage), errno \(systemError)."
                            )
                        }
                        try? self.writeProgress(
                            phase: "running",
                            message: "JIT TXM verificato; caricamento del guest…",
                            startedAt: startedAt,
                            to: responseURL
                        )
                    }

                    // Freeze every security-sensitive sandbox value before the first
                    // guest constructor can execute. The guest may mutate environ for
                    // compatibility, but those writes no longer alter its authority.
                    guard mosaicSandboxFreezeEnvironment() != 0 else {
                        throw self.runnerError("Impossibile congelare la configurazione sandbox del runner.")
                    }

                    // Match Darwin startup ordering: dyld executes the guest's
                    // initializers during dlopen, before LC_MAIN. Install the guest
                    // process globals first so constructors observe the same argv,
                    // envp and progname as the eventual entry point.
                    guard let processGlobals = mosaicGuestPushProcessGlobals(
                        argc, argumentBuffer.baseAddress, environ
                    ) else {
                        throw self.runnerError("Memoria insufficiente per il contesto processo Darwin.")
                    }
                    defer { mosaicGuestPopProcessGlobals(processGlobals) }

                    let bundleContext = guestBundleURL.path.withCString { bundlePath in
                        MOSAICGuestProcessContextSetBundlePath(bundlePath)
                    }
                    guard bundleContext == MOSAICGuestProcessContextOK else {
                        throw self.runnerError(
                            "Impossibile virtualizzare NSBundle per il guest (\(bundleContext.rawValue))."
                        )
                    }
                    let argumentContext = argumentBuffer.baseAddress!.withMemoryRebound(
                        to: UnsafePointer<CChar>?.self, capacity: argumentStrings.count + 1
                    ) { readOnlyArguments in
                        MOSAICGuestProcessContextSetArguments(argc, readOnlyArguments)
                    }
                    guard argumentContext == MOSAICGuestProcessContextOK else {
                        MOSAICGuestProcessContextReset()
                        throw self.runnerError(
                            "Impossibile virtualizzare NSProcessInfo per il guest (\(argumentContext.rawValue))."
                        )
                    }
                    defer { MOSAICGuestProcessContextReset() }

                    guard let handle = dlopen(executableURL.path, RTLD_LAZY | RTLD_GLOBAL) else {
                        let reason = dlerror().map { String(cString: $0) }
                            ?? "dyld non ha fornito dettagli."
                        throw self.runnerError("dlopen: \(reason)")
                    }
                    try self.writeProgress(
                        phase: "symbols",
                        message: "Mach-O caricato; ricerca dell’entry point…",
                        startedAt: startedAt,
                        to: responseURL
                    )

                    guard let loadedImage = mosaicLoadedGuestImage(
                        executablePath: executableURL.path
                    ) else {
                        throw self.runnerError("L'immagine guest caricata non è identificabile in dyld.")
                    }
                    let imageHeader = loadedImage.0
                    let imageSlide = loadedImage.1
                    let lcMainMetadata = mosaicLCMainEntryPoint(
                        from: imageHeader, slide: imageSlide
                    )
                    let symbol: UnsafeMutableRawPointer
                    let requestedStackSize = lcMainMetadata?.1 ?? 0
                    let usedLCMain: Bool
                    if let exportedMain = mosaicGuestOwnedMain(handle, imageHeader) {
                        // Prefer the image-owned C main when it exists. Some desktop
                        // executables expose a public main plus an LC_MAIN startup
                        // thunk with dyld-private assumptions. Calling that thunk as
                        // a normal function regresses otherwise valid applications
                        // (FreeCAD is one such case). LC_MAIN remains authoritative
                        // metadata and the fallback when main is not exported.
                        symbol = exportedMain
                        usedLCMain = false
                    } else if let resolved = lcMainMetadata {
                        symbol = resolved.0
                        usedLCMain = true
                    } else {
                        throw self.runnerError(
                            "Il guest non espone un main posseduto dall'immagine né un LC_MAIN valido."
                        )
                    }
                    let entryDiagnostic = usedLCMain
                        ? "[MosaicRunner] entry source=LC_MAIN abi=argc,argv,envp,apple\n"
                        : "[MosaicRunner] entry source=image-owned-main lc-main-metadata=preserved\n"
                    entryDiagnostic.withCString { bytes in
                        _ = write(STDERR_FILENO, bytes, strlen(bytes))
                    }

                    typealias GuestMain = @convention(c) (
                        Int32,
                        UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
                        UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
                        UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?
                    ) -> Int32
                    typealias GuestGLFWGetError = @convention(c) (
                        UnsafeMutablePointer<UnsafePointer<CChar>?>?
                    ) -> Int32
                    let entry = unsafeBitCast(symbol, to: GuestMain.self)
                    let glfwSymbol = dlsym(handle, "glfwGetError")
                    let glfwGetError = glfwSymbol.map {
                        unsafeBitCast($0, to: GuestGLFWGetError.self)
                    }
                    // Missing optional diagnostics are normal. Keep the guest's
                    // first dlerror() deterministic and independent of the runner.
                    _ = dlerror()

                    // Darwin's LC_MAIN contract is four arguments: argc, argv,
                    // envp and the kernel/dyld "apple" vector. Supplying only
                    // two or three leaves x2/x3 undefined on arm64 and breaks
                    // runtimes which inspect process metadata during startup.
                    var appleArguments: [UnsafeMutablePointer<CChar>?] = []
                    let appleExecutablePath = "executable_path=\(executableURL.path)"
                    guard let duplicatedApplePath = strdup(appleExecutablePath) else {
                        throw self.runnerError("Memoria insufficiente durante la preparazione di apple[].")
                    }
                    appleArguments.append(duplicatedApplePath)
                    appleArguments.append(nil)
                    defer {
                        for argument in appleArguments { free(argument) }
                    }

                    try self.writeProgress(
                        phase: terminalEnabled ? "terminal-preparing" : "running",
                        message: terminalEnabled
                            ? "Preparazione PTY interattivo del guest…"
                            : "Entry point avviato nel runner AOT (main thread).",
                        startedAt: startedAt,
                        to: responseURL
                    )
                    // The extension main thread stack is far smaller than
                    // what desktop Chromium expects for its browser main
                    // thread. Enter the guest on a dedicated 64 MB guarded
                    // stack so deep guest initialization cannot overflow.
                    let stackNote = String(
                        format: "[MosaicRunner] stack guest: %.0f MB riservati con guard page\n",
                        Double(mosaicGuestEffectiveStackBytes(requestedStackSize)) / (1024.0 * 1024.0)
                    )
                    stackNote.withCString { bytes in
                        _ = write(STDERR_FILENO, bytes, strlen(bytes))
                    }
                    mosaicGuestLogAddressSpaceLimit()
                    let exitCode: Int32
                    if terminalEnabled {
                        let controlDirectory = groupURL
                            .appendingPathComponent("MosaicRunner/requests", isDirectory: true)
                            .appendingPathComponent(requestID, isDirectory: true)
                        try FileManager.default.createDirectory(
                            at: controlDirectory,
                            withIntermediateDirectories: true
                        )
                        let attachedURL = controlDirectory.appendingPathComponent("terminal-attached")
                        try? FileManager.default.removeItem(at: attachedURL)

                        let terminalInputURL = controlDirectory.appendingPathComponent("terminal.input")
                        let terminalOutputURL = controlDirectory.appendingPathComponent("terminal.output")
                        let terminalResizeURL = controlDirectory.appendingPathComponent("terminal.resize")
                        for url in [terminalInputURL, terminalOutputURL, terminalResizeURL] {
                            try? FileManager.default.removeItem(at: url)
                            guard FileManager.default.createFile(
                                atPath: url.path, contents: Data(),
                                attributes: [.posixPermissions: 0o600]
                            ) else {
                                throw self.runnerError("Impossibile preparare il transport VTTY del guest.")
                            }
                        }

                        let outputHandle = try FileHandle(forWritingTo: terminalOutputURL)
                        let inputHandle = try FileHandle(forReadingFrom: terminalInputURL)
                        let resizeHandle = try FileHandle(forReadingFrom: terminalResizeURL)
                        defer {
                            try? outputHandle.close()
                            try? inputHandle.close()
                            try? resizeHandle.close()
                        }
                        let pty = mosaicRunnerPTYCreateWithTransportFDs(
                            outputHandle.fileDescriptor, inputHandle.fileDescriptor,
                            resizeHandle.fileDescriptor, terminalColumns, terminalRows
                        )
                        guard let pty else {
                            throw self.runnerError("Impossibile creare il terminale virtuale del guest.")
                        }
                        defer { mosaicRunnerPTYRestoreAndDestroy(pty) }
                        try self.writeProgress(
                            phase: "terminal-ready",
                            message: "PTY pronto; attesa del frontend terminale…",
                            startedAt: startedAt,
                            to: responseURL
                        )
                        let attachDeadline = Date().addingTimeInterval(15.0)
                        while !FileManager.default.fileExists(atPath: attachedURL.path) {
                            guard Date() < attachDeadline else {
                                throw self.runnerError("Timeout durante il collegamento del frontend PTY.")
                            }
                            usleep(10_000)
                        }
                        guard mosaicRunnerPTYAttach(pty) == 0 else {
                            throw self.runnerError("Impossibile collegare stdio al PTY del guest.")
                        }
                        exitCode = appleArguments.withUnsafeMutableBufferPointer { appleBuffer in
                            mosaicGuestRunOnLargeStackPrepared(
                                entry, argc, argumentBuffer.baseAddress, environ, appleBuffer.baseAddress,
                                requestedStackSize
                            )
                        }
                    } else {
                        exitCode = appleArguments.withUnsafeMutableBufferPointer { appleBuffer in
                            mosaicGuestRunOnLargeStackPrepared(
                                entry, argc, argumentBuffer.baseAddress, environ, appleBuffer.baseAddress,
                                requestedStackSize
                            )
                        }
                    }
                    if exitCode != 0, let glfwGetError {
                        var description: UnsafePointer<CChar>?
                        let errorCode = glfwGetError(&description)
                        let message = description.map { String(cString: $0) } ?? "nessuna descrizione"
                        let diagnostic = String(
                            format: "[MosaicRunner] GLFW error 0x%08X: %@\n",
                            errorCode,
                            message
                        )
                        diagnostic.withCString { bytes in
                            _ = write(STDERR_FILENO, bytes, strlen(bytes))
                        }
                    }
                    return exitCode
                    }
                }
            }
            let exitCode: Int32
            if Thread.isMainThread {
                exitCode = try runGuest()
            } else {
                exitCode = try DispatchQueue.main.sync(execute: runGuest)
            }
            try writeResponse([
                "state": "completed",
                "title": "Guest terminato",
                "message": "Exit code \(exitCode)",
                "exitCode": exitCode,
                "duration": Date().timeIntervalSince(startedAt),
                "runnerSlot": identity.slotIndex,
                "runnerGeneration": generation,
            ], to: responseURL)
            context.completeRequest(returningItems: nil)
            fflush(nil)
            _exit(0)
        } catch {
            try? writeResponse([
                "state": "error",
                "title": "Avvio guest fallito",
                "message": error.localizedDescription,
                "runnerSlot": identity.slotIndex,
                "runnerGeneration": generation,
            ], to: responseURL)
            context.cancelRequest(withError: error)
            fflush(nil)
            _exit(1)
        }
    }

    private func validatedGuestArguments(request: [AnyHashable: Any]) throws -> [String] {
        guard let rawArguments = request["guestArguments"] else { return [] }
        guard let arguments = rawArguments as? [String] else {
            throw runnerError("guestArguments deve essere un array di stringhe.")
        }
        guard arguments.count <= mosaicMaxGuestArgumentCount else {
            throw runnerError("Troppi argomenti guest (massimo \(mosaicMaxGuestArgumentCount)).")
        }

        var totalBytes = 0
        for argument in arguments {
            let bytes = argument.utf8.count
            guard !argument.utf8.contains(0) else {
                throw runnerError("Un argomento guest contiene un byte NUL.")
            }
            guard bytes <= mosaicMaxGuestArgumentLength else {
                throw runnerError("Un argomento guest supera il limite di \(mosaicMaxGuestArgumentLength) byte.")
            }
            guard totalBytes <= mosaicMaxGuestArgumentBytes - bytes else {
                throw runnerError("Gli argomenti guest superano il limite complessivo di \(mosaicMaxGuestArgumentBytes) byte.")
            }
            totalBytes += bytes
        }
        return arguments
    }

    private func resetPrivateGenerationState(
        generation: UInt64,
        nativeMobileGuest: Bool
    ) throws {
        let fileManager = FileManager.default
        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        let root = nativeMobileGuest
            ? home.appendingPathComponent("MosaicRunner", isDirectory: true)
            : home.appendingPathComponent("Documents/MosaicRunner", isDirectory: true)
        if fileManager.fileExists(atPath: root.path) { try fileManager.removeItem(at: root) }

        if nativeMobileGuest {
            // Previous generations may have left these as symlinks into another
            // app's VFS data root. Remove the links/directories before staging;
            // configureNativeMobileDataContainer installs the new generation's
            // isolated bindings after the guest bundle is available.
            for name in ["Documents", "Library"] {
                let url = home.appendingPathComponent(name, isDirectory: true)
                if fileManager.fileExists(atPath: url.path) ||
                    (try? url.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) == true {
                    try? fileManager.removeItem(at: url)
                }
                try fileManager.createDirectory(at: url, withIntermediateDirectories: true)
            }
        }

        try fileManager.createDirectory(at: root, withIntermediateDirectories: true)
        try String(generation).write(
            to: root.appendingPathComponent("generation"),
            atomically: true,
            encoding: .utf8
        )
    }

    private func configureNativeMobileDataContainer(for guestBundleURL: URL) throws {
        let fileManager = FileManager.default
        let infoURL = guestBundleURL.appendingPathComponent("Info.plist")
        guard let info = NSDictionary(contentsOf: infoURL) as? [String: Any],
              let bundleIdentifier = info["CFBundleIdentifier"] as? String,
              !bundleIdentifier.isEmpty
        else {
            throw runnerError("Il bundle iOS/iPadOS non espone un CFBundleIdentifier valido.")
        }
        guard let vfsContainer = fileManager.containerURL(
            forSecurityApplicationGroupIdentifier: mosaicVFSAppGroupIdentifier
        ) else {
            throw runnerError("Il VFS condiviso non è disponibile nella runner slot.")
        }

        let vfsRoot = vfsContainer.appendingPathComponent("MosaicVFS", isDirectory: true)
        let indexURL = vfsRoot
            .appendingPathComponent("Applications", isDirectory: true)
            .appendingPathComponent(".library.json")
        guard let indexData = try? Data(contentsOf: indexURL),
              let records = try? JSONSerialization.jsonObject(with: indexData) as? [[String: Any]],
              let record = records.first(where: {
                  ($0["bundleIdentifier"] as? String) == bundleIdentifier &&
                  (($0["guestKind"] as? NSNumber)?.intValue ?? 0) == 1
              }),
              let entryID = record["id"] as? String,
              !entryID.isEmpty
        else {
            throw runnerError("Metadata AppData non trovati per \(bundleIdentifier).")
        }

        let dataRoot = vfsRoot
            .appendingPathComponent("AppData", isDirectory: true)
            .appendingPathComponent(entryID, isDirectory: true)
        let persistentDocuments = dataRoot.appendingPathComponent("Documents", isDirectory: true)
        let persistentLibrary = dataRoot.appendingPathComponent("Library", isDirectory: true)
        let persistentTemporary = dataRoot.appendingPathComponent("tmp", isDirectory: true)
        for directory in [
            persistentDocuments,
            persistentLibrary,
            persistentLibrary.appendingPathComponent("Caches", isDirectory: true),
            persistentLibrary.appendingPathComponent("Preferences", isDirectory: true),
            persistentTemporary,
        ] {
            try fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
        }

        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        let privateDocuments = home.appendingPathComponent("Documents", isDirectory: true)
        let privateLibrary = home.appendingPathComponent("Library", isDirectory: true)
        for (privateURL, persistentURL) in [
            (privateDocuments, persistentDocuments),
            (privateLibrary, persistentLibrary),
        ] {
            try? fileManager.removeItem(at: privateURL)
            try fileManager.createSymbolicLink(at: privateURL, withDestinationURL: persistentURL)
        }

        setenv("HOME", dataRoot.path, 1)
        setenv("CFFIXED_USER_HOME", dataRoot.path, 1)
        setenv("TMPDIR", persistentTemporary.path, 1)
        setenv("MOSAIC_GUEST_DATA_PATH", dataRoot.path, 1)
    }

    private func openRunnerDirectory(_ name: String, parentFD: Int32) throws -> Int32 {
        if mkdirat(parentFD, name, mode_t(0o700)) != 0 && errno != EEXIST {
            throw runnerError("Impossibile creare la directory del runner: \(name).")
        }
        let fd = openat(parentFD, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
        guard fd >= 0 else {
            throw runnerError("Directory runner non sicura: \(name).")
        }
        var info = stat()
        guard fstat(fd, &info) == 0,
              (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFDIR) else {
            close(fd)
            throw runnerError("Directory runner non valida: \(name).")
        }
        return fd
    }

    private func prepareOutput(groupURL: URL, requestID: String) throws -> Int32 {
        let groupFD = open(groupURL.path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
        guard groupFD >= 0 else { throw runnerError("Container runner non accessibile in modo sicuro.") }
        defer { close(groupFD) }

        let runnerFD = try openRunnerDirectory("MosaicRunner", parentFD: groupFD)
        defer { close(runnerFD) }
        let outputDirectoryFD = try openRunnerDirectory("output", parentFD: runnerFD)
        defer { close(outputDirectoryFD) }

        let fileName = requestID + ".log"
        if unlinkat(outputDirectoryFD, fileName, 0) != 0 && errno != ENOENT {
            throw runnerError("Impossibile sostituire in sicurezza il log del runner.")
        }
        let fd = openat(
            outputDirectoryFD, fileName,
            O_WRONLY | O_APPEND | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
            mode_t(0o600)
        )
        guard fd >= 0 else { throw runnerError("Impossibile creare il log del runner.") }

        var info = stat()
        guard fstat(fd, &info) == 0,
              (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFREG),
              info.st_nlink == 1 else {
            close(fd)
            throw runnerError("Log runner non valido o collegato più volte.")
        }
        return fd
    }

    private func captureOutput(to crashLogFD: Int32, run: () throws -> Int32) throws -> Int32 {
        guard crashLogFD >= 0 else { throw runnerError("Log runner non valido.") }
        let savedStdout = dup(STDOUT_FILENO)
        let savedStderr = dup(STDERR_FILENO)
        guard savedStdout >= 0, savedStderr >= 0 else {
            if savedStdout >= 0 { close(savedStdout) }
            if savedStderr >= 0 { close(savedStderr) }
            throw runnerError("Impossibile catturare stdout/stderr del guest.")
        }

        fflush(nil)
        setvbuf(stdout, nil, _IONBF, 0)
        setvbuf(stderr, nil, _IONBF, 0)
        dup2(crashLogFD, STDOUT_FILENO)
        dup2(crashLogFD, STDERR_FILENO)
        mosaicGuestInstallAltstack()
        installCrashLogging(to: crashLogFD)

        let banner: StaticString = "[MosaicRunner] stream attivo: stdout/stderr del guest canalizzati\n"
        banner.withUTF8Buffer { bytes in
            if let base = bytes.baseAddress { _ = write(crashLogFD, base, bytes.count) }
        }

        let mainProbe = MainThreadProbe()
        mainProbe.arm(period: 5.0)
        defer { mainProbe.stop() }
        let startedTick = Date()
        let heartbeat = DispatchSource.makeTimerSource(queue: .global(qos: .utility))
        heartbeat.schedule(deadline: .now() + 5.0, repeating: 5.0)
        heartbeat.setEventHandler {
            let elapsed = Int(Date().timeIntervalSince(startedTick))
            let availableMB = os_proc_available_memory() / (1024 * 1024)
            let residentMB = mosaicResidentMemoryMB()
            let line = "[MosaicRunner] heartbeat t=\(elapsed)s rss=\(residentMB)MB avail=\(availableMB)MB main=\(mainProbe.count)\n"
            line.withCString { bytes in _ = write(crashLogFD, bytes, strlen(bytes)) }
        }
        heartbeat.resume()

        defer {
            heartbeat.cancel()
            fflush(nil)
            restoreCrashLogging()
            dup2(savedStdout, STDOUT_FILENO)
            dup2(savedStderr, STDERR_FILENO)
            close(savedStdout)
            close(savedStderr)
        }

        do {
            return try run()
        } catch {
            let diagnostic = "[MosaicRunner] runner error: \(error.localizedDescription)\n"
            diagnostic.withCString { bytes in _ = write(STDERR_FILENO, bytes, strlen(bytes)) }
            throw error
        }
    }

    private func writeProgress(
        phase: String,
        message: String,
        startedAt: Date,
        to url: URL,
        extra: [String: Any] = [:]
    ) throws {
        var response: [String: Any] = [
            "state": "progress",
            "phase": phase,
            "title": "Avvio guest",
            "message": message,
            "duration": Date().timeIntervalSince(startedAt),
        ]
        for (key, value) in extra { response[key] = value }
        try writeResponse(response, to: url)
    }

    private func stageBundle(
        sourceBundlePath: String,
        groupURL: URL,
        cacheKey: String,
        executableRelativePath: String,
        nativeMobileGuest: Bool
    ) throws -> URL {
        let fileManager = FileManager.default
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "._-"))
        guard !cacheKey.isEmpty,
              cacheKey.unicodeScalars.allSatisfy({ allowed.contains($0) }),
              !executableRelativePath.hasPrefix("/"),
              !executableRelativePath.split(separator: "/").contains("..")
        else {
            throw runnerError("Percorso del bundle guest non valido.")
        }

        let sourceBundle = URL(fileURLWithPath: sourceBundlePath, isDirectory: true)
            .standardizedFileURL
        var allowedSourceRoots = [
            groupURL
                .appendingPathComponent("MosaicRunner/bundles", isDirectory: true)
                .standardizedFileURL.path + "/"
        ]
        if let persistentGroup = fileManager.containerURL(
            forSecurityApplicationGroupIdentifier: "group.dev.mosaic.vfs"
        ), let runnerIdentifier = Bundle.main.bundleIdentifier, !runnerIdentifier.isEmpty {
            allowedSourceRoots.append(
                persistentGroup
                    .appendingPathComponent("MosaicRunner/PreparedBundles", isDirectory: true)
                    .appendingPathComponent(runnerIdentifier, isDirectory: true)
                    .appendingPathComponent("bundles", isDirectory: true)
                    .standardizedFileURL.path + "/"
            )
        }
        guard allowedSourceRoots.contains(where: { sourceBundle.path.hasPrefix($0) }) else {
            throw runnerError("Il bundle guest non proviene da una cache Mosaic autorizzata.")
        }

        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        let bundlesRoot = (nativeMobileGuest
            ? home.appendingPathComponent("MosaicRunner", isDirectory: true)
            : home.appendingPathComponent("Documents/MosaicRunner", isDirectory: true))
            .appendingPathComponent("Bundles", isDirectory: true)
        let destinationRoot = bundlesRoot.appendingPathComponent(cacheKey, isDirectory: true)
        let destinationBundle = destinationRoot.appendingPathComponent("Guest.app", isDirectory: true)
        let destinationExecutable = destinationBundle.appendingPathComponent(executableRelativePath)
        let marker = destinationRoot.appendingPathComponent("ready.version")
        if fileManager.fileExists(atPath: destinationExecutable.path),
           (try? String(contentsOf: marker, encoding: .utf8)) == cacheKey {
            return destinationExecutable
        }

        try fileManager.createDirectory(at: bundlesRoot, withIntermediateDirectories: true)
        let temporaryRoot = bundlesRoot.appendingPathComponent(
            ".\(cacheKey).\(UUID().uuidString).tmp",
            isDirectory: true
        )
        try? fileManager.removeItem(at: temporaryRoot)
        try fileManager.createDirectory(at: temporaryRoot, withIntermediateDirectories: true)
        let temporaryBundle = temporaryRoot.appendingPathComponent("Guest.app", isDirectory: true)
        do {
            try fileManager.copyItem(at: sourceBundle, to: temporaryBundle)
            try cacheKey.write(
                to: temporaryRoot.appendingPathComponent("ready.version"),
                atomically: true,
                encoding: .utf8
            )
            try? fileManager.removeItem(at: destinationRoot)
            try fileManager.moveItem(at: temporaryRoot, to: destinationRoot)
        } catch {
            try? fileManager.removeItem(at: temporaryRoot)
            throw error
        }

        try fileManager.setAttributes([.posixPermissions: 0o755], ofItemAtPath: destinationExecutable.path)
        return destinationExecutable
    }

    private func writeResponse(_ response: [String: Any], to url: URL) throws {
        try FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(),
            withIntermediateDirectories: true
        )
        let data = try PropertyListSerialization.data(
            fromPropertyList: response,
            format: .binary,
            options: 0
        )
        try data.write(to: url, options: .atomic)
    }

    private func installCompatibilityShims() -> [String] {
        loadedCompatibilityBundles.removeAll(keepingCapacity: true)
        let bundledFrameworksURL = Bundle.main.bundleURL.appendingPathComponent("Frameworks", isDirectory: true)
        let shimCandidates = [
            bundledFrameworksURL.appendingPathComponent("MosaicAppKitCompat.framework/MosaicAppKitCompat").path,
            bundledFrameworksURL.appendingPathComponent("MC.framework/MC").path,
            bundledFrameworksURL.appendingPathComponent("M2.framework/M2").path,
            bundledFrameworksURL.appendingPathComponent("CFN.framework/CFN").path,
            bundledFrameworksURL.appendingPathComponent("MI.framework/MI").path,
            bundledFrameworksURL.appendingPathComponent("MH.framework/MH").path,
            bundledFrameworksURL.appendingPathComponent("M8.framework/M8").path,
            bundledFrameworksURL.appendingPathComponent("MQ.framework/MQ").path,
            bundledFrameworksURL.appendingPathComponent("MS.framework/MS").path,
            bundledFrameworksURL.appendingPathComponent("MT.framework/MT").path,
            bundledFrameworksURL.appendingPathComponent("ColorSync.framework/ColorSync").path,
            bundledFrameworksURL.appendingPathComponent("MV.framework/MV").path,
            bundledFrameworksURL.appendingPathComponent("MW.framework/MW").path,
            bundledFrameworksURL.appendingPathComponent("MZ.framework/MZ").path,
            bundledFrameworksURL.appendingPathComponent("MHIT.framework/MHIT").path,
            bundledFrameworksURL.appendingPathComponent("MosaicIOKitShim.framework/MosaicIOKitShim").path,
        ]
        var loaded: [String] = []
        for candidate in shimCandidates {
            guard FileManager.default.fileExists(atPath: candidate) else { continue }
            if let providerHandle = dlopen(candidate, RTLD_NOW | RTLD_GLOBAL) {
                let frameworkURL = URL(fileURLWithPath: candidate).deletingLastPathComponent()
                let isCoreGraphicsProvider = candidate.hasSuffix("/MT.framework/MT")
                let coreGraphicsSymbol = isCoreGraphicsProvider &&
                    dlsym(providerHandle, "CGDisplayMirrorsDisplay") != nil ? "symbol" : ""
                if let bundle = Bundle(url: frameworkURL) {
                    loadedCompatibilityBundles.append(bundle)
                    let identifier = bundle.bundleIdentifier ?? "-"
                    loaded.append("\(frameworkURL.deletingPathExtension().lastPathComponent)[\(identifier)\(coreGraphicsSymbol)]")
                } else {
                    let name = URL(fileURLWithPath: candidate).deletingPathExtension().lastPathComponent
                    loaded.append("\(name)[\(coreGraphicsSymbol)]")
                }
            } else {
                let frameworkName = URL(fileURLWithPath: candidate)
                    .deletingLastPathComponent()
                    .deletingPathExtension()
                    .lastPathComponent
                let reason = dlerror().map { String(cString: $0) } ?? "dyld non ha fornito dettagli"
                loaded.append("\(frameworkName)[load failed: \(reason)]")
            }
        }
        let coreGraphicsDisplayProvider = dlsym(nil, "CGDisplayMirrorsDisplay") != nil
            ? "available" : "missing"
        loaded.append("CGDisplayMirrorsDisplay[\(coreGraphicsDisplayProvider)]")
        return loaded
    }

    private func installCrashLogging(to fd: Int32) {
        mosaicCrashLogFD = fd
        // SA_ONSTACK keeps the handler alive when the guest overflows its
        // stack: the fault unwinds onto the alternate signal stack instead
        // of dying with an unloggable double fault.
        for signalNumber in mosaicCrashSignals {
            var previous: UnsafeMutableRawPointer?
            if mosaicGuestSigactionOnstack(signalNumber, mosaicCrashHandler, &previous) == 0 {
                mosaicCrashOld[signalNumber] = previous
            }
        }
        // The siginfo logger overwrites the handlers above and chains back
        // into mosaicCrashHandler, adding the exact faulting PC to the log.
        mosaicGuestInstallFaultInfoLogger(mosaicCrashHandler, fd)
    }

    private func restoreCrashLogging() {
        for (signalNumber, previous) in mosaicCrashOld {
            mosaicGuestSigactionRestore(signalNumber, previous)
        }
        mosaicCrashOld.removeAll()
        mosaicCrashLogFD = -1
    }

    private func runnerError(_ message: String) -> NSError {
        NSError(
            domain: "dev.mosaic.runner",
            code: 1,
            userInfo: [NSLocalizedDescriptionKey: message]
        )
    }
}
