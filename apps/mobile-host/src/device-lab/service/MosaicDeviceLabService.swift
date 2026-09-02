/*
 * Mosaic — mobile Device Lab service.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: opt-in Bonjour Device Lab host, verified pairing UI and semantic
 * health snapshot collector for the real Mosaic mobile runtime.
 * Changelog:
 * - 2026-08-30: initial mobile host, verification UX and runtime health snapshot.
 */
import Combine
import Darwin
import Foundation
import UIKit

@MainActor
@objc(MOSAICDeviceLabService)
final class MosaicDeviceLabService: NSObject {
    static let enabledDefaultsKey = "MosaicDeviceLabEnabled"
    static let preferenceDidChangeNotification = Notification.Name("dev.mosaic.device-lab.preference-changed")

    private static let deviceIDDefaultsKey = "MosaicDeviceLabDeviceID"
    private static let shared = MosaicDeviceLabService()

    private var host: DeviceLabHost?
    private var sessions: [UUID: DeviceLabSession] = [:]
    private var stateObservers: [UUID: AnyCancellable] = [:]
    private var lifecycleStarted = false
    private var applicationActive = false
    private var verificationSessionID: UUID?

    @objc(startSharedService)
    static func startSharedService() {
        shared.startLifecycle()
    }

    private override init() {
        super.init()
    }

    private func startLifecycle() {
        guard !lifecycleStarted else { return }
        lifecycleStarted = true
        let center = NotificationCenter.default
        center.addObserver(
            self,
            selector: #selector(preferenceChanged),
            name: Self.preferenceDidChangeNotification,
            object: nil
        )
        center.addObserver(
            self,
            selector: #selector(applicationDidBecomeActive),
            name: UIApplication.didBecomeActiveNotification,
            object: nil
        )
        center.addObserver(
            self,
            selector: #selector(applicationWillResignActive),
            name: UIApplication.willResignActiveNotification,
            object: nil
        )
        applicationActive = UIApplication.shared.applicationState == .active
        refreshHostingState()
    }

    @objc private func preferenceChanged() {
        refreshHostingState()
    }

    @objc private func applicationDidBecomeActive() {
        applicationActive = true
        refreshHostingState()
    }

    @objc private func applicationWillResignActive() {
        applicationActive = false
        stopHost()
    }

    private var isEnabled: Bool {
        UserDefaults.standard.bool(forKey: Self.enabledDefaultsKey)
    }

    private func refreshHostingState() {
        guard isEnabled, applicationActive else {
            stopHost()
            return
        }
        startHostIfNeeded()
    }

    private func startHostIfNeeded() {
        guard host == nil else { return }
        let host = DeviceLabHost { [weak self] transport in
            self?.accept(transport)
        }
        self.host = host
        host.start(
            serviceName: serviceName,
            deviceClass: deviceClass,
            mosaicVersion: mosaicVersion
        )
    }

    private func stopHost() {
        host?.stop()
        host = nil
        for session in sessions.values { session.close() }
        sessions.removeAll()
        stateObservers.removeAll()
        verificationSessionID = nil
    }

    private func accept(_ transport: DeviceLabTransportConnection) {
        let session = DeviceLabSession(
            transport: transport,
            role: .mobile,
            snapshotProvider: { [weak self] in
                guard let self else { throw DeviceLabMobileError.serviceUnavailable }
                return try self.collectSnapshot()
            }
        )
        sessions[session.id] = session
        stateObservers[session.id] = session.$state
            .removeDuplicates()
            .sink { [weak self, weak session] state in
                guard let self, let session else { return }
                self.handle(state: state, for: session)
            }
        session.start(displayName: serviceName, mosaicVersion: mosaicVersion)
    }

    private func handle(state: DeviceLabConnectionState, for session: DeviceLabSession) {
        switch state {
        case .verificationRequired(let code):
            presentVerification(for: session, code: code)
        case .connected:
            if verificationSessionID == session.id { verificationSessionID = nil }
        case .failed, .closed:
            if verificationSessionID == session.id { verificationSessionID = nil }
            removeSessionLater(session.id)
        default:
            break
        }
    }

    private func removeSessionLater(_ id: UUID) {
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(1))
            self?.sessions.removeValue(forKey: id)
            self?.stateObservers.removeValue(forKey: id)
        }
    }

    private func presentVerification(for session: DeviceLabSession, code: String) {
        guard verificationSessionID == nil || verificationSessionID == session.id else {
            session.confirmVerification(false)
            return
        }
        guard let presenter = topViewController() else {
            Task { @MainActor [weak self, weak session] in
                try? await Task.sleep(for: .milliseconds(300))
                guard let self, let session,
                      case .verificationRequired(let currentCode) = session.state else { return }
                self.presentVerification(for: session, code: currentCode)
            }
            return
        }
        if presenter.presentedViewController is UIAlertController { return }

        verificationSessionID = session.id
        let alert = UIAlertController(
            title: "Connetti a Mosaic Laboratory",
            message: "Verifica che sul Mac compaia lo stesso codice:\n\n\(code)\n\nLa sessione è cifrata e resta attiva solo mentre Mosaic è in primo piano.",
            preferredStyle: .alert
        )
        alert.addAction(UIAlertAction(title: "Rifiuta", style: .destructive) { [weak self, weak session] _ in
            self?.verificationSessionID = nil
            session?.confirmVerification(false)
        })
        alert.addAction(UIAlertAction(title: "I codici coincidono", style: .default) { [weak self, weak session] _ in
            self?.verificationSessionID = nil
            session?.confirmVerification(true)
        })
        presenter.present(alert, animated: true)
    }

    private func topViewController() -> UIViewController? {
        var root: UIViewController?
        for case let scene as UIWindowScene in UIApplication.shared.connectedScenes
        where scene.activationState == .foregroundActive || scene.activationState == .foregroundInactive {
            root = scene.windows.first(where: \.isKeyWindow)?.rootViewController
                ?? scene.windows.first(where: { !$0.isHidden })?.rootViewController
            if root != nil { break }
        }
        var current = root
        while let controller = current {
            if let presented = controller.presentedViewController, !presented.isBeingDismissed {
                current = presented
            } else if let navigation = controller as? UINavigationController {
                current = navigation.visibleViewController
            } else if let tab = controller as? UITabBarController {
                current = tab.selectedViewController
            } else if let split = controller as? UISplitViewController {
                current = split.viewControllers.last
            } else {
                return controller
            }
        }
        return root
    }

    private func collectSnapshot() throws -> DeviceLabSnapshot {
        let runtime = MOSAICDeviceLabBridge.runtimeState()
        let aotRecords = MOSAICDeviceLabBridge.aotInventory().compactMap(makeAOTRecord)
        let supportPacks = MOSAICDeviceLabBridge.activeSupportPacks()
        let technical = technicalInfo()
        var issues = healthIssues(runtime: runtime, aotRecords: aotRecords, technical: technical)
        issues.sort {
            if $0.severity != $1.severity { return $0.severity > $1.severity }
            if $0.category != $1.category { return $0.category < $1.category }
            return $0.code < $1.code
        }

        let score = issues.reduce(100) { score, issue in
            let deduction: Int
            switch issue.severity {
            case .info: deduction = 0
            case .warning: deduction = 8
            case .error: deduction = 18
            case .critical: deduction = 30
            }
            return max(0, score - deduction)
        }
        let health = DeviceLabRuntimeHealth(
            score: score,
            activeSessions: int(runtime["activeSessions"]),
            runnerSlotsTotal: int(runtime["runnerSlotsTotal"]),
            runnerSlotsAvailable: int(runtime["runnerSlotsAvailable"]),
            installedSupportPacks: int(runtime["installedSupportPacks"]),
            rejectedSupportPacks: int(runtime["rejectedSupportPacks"]),
            aotImagesReady: int(runtime["aotImagesReady"]),
            aotImagesUnhealthy: int(runtime["aotImagesUnhealthy"]),
            aotCacheBytes: uint64(runtime["aotCacheBytes"]),
            sandboxEnabled: bool(runtime["strictRunnerIsolation"]),
            issues: issues
        )
        return DeviceLabSnapshot(
            technical: technical,
            health: health,
            aotImages: aotRecords,
            activeSupportPacks: supportPacks
        )
    }

    private func makeAOTRecord(_ raw: [String: Any]) -> DeviceLabAOTRecord? {
        guard let applicationName = raw["applicationName"] as? String,
              let applicationIdentifier = raw["applicationIdentifier"] as? String,
              let stateText = raw["state"] as? String else { return nil }
        return DeviceLabAOTRecord(
            applicationName: applicationName,
            applicationIdentifier: applicationIdentifier,
            imagePath: raw["imagePath"] as? String ?? "",
            state: DeviceLabAOTState(rawValue: stateText) ?? .unknown,
            formatVersion: UInt32(clamping: uint64(raw["formatVersion"])),
            imageBytes: uint64(raw["imageBytes"]),
            guestImageBytes: uint64(raw["guestImageBytes"]),
            segmentCount: uint64(raw["segmentCount"]),
            codeSignatureBytes: uint64(raw["codeSignatureBytes"]),
            temporaryArtifactCount: uint64(raw["temporaryArtifactCount"]),
            reason: raw["reason"] as? String ?? ""
        )
    }

    private func technicalInfo() -> DeviceLabTechnicalInfo {
        let process = ProcessInfo.processInfo
        UIDevice.current.isBatteryMonitoringEnabled = true
        let storage = storageCapacity()
        let identifier = modelIdentifier
        let batteryLevel = UIDevice.current.batteryLevel >= 0 ? Double(UIDevice.current.batteryLevel) : nil
        return DeviceLabTechnicalInfo(
            deviceID: persistentDeviceID,
            deviceName: UIDevice.current.name,
            deviceClass: deviceClass,
            modelIdentifier: identifier,
            modelName: "\(UIDevice.current.model) (\(identifier))",
            osName: UIDevice.current.systemName,
            osVersion: UIDevice.current.systemVersion,
            osBuild: sysctlString("kern.osversion"),
            architecture: machineArchitecture,
            processorCount: process.processorCount,
            activeProcessorCount: process.activeProcessorCount,
            physicalMemoryBytes: process.physicalMemory,
            storageTotalBytes: storage.total,
            storageAvailableBytes: storage.available,
            batteryLevel: batteryLevel,
            batteryState: batteryStateName,
            thermalState: thermalStateName(process.thermalState),
            lowPowerModeEnabled: process.isLowPowerModeEnabled,
            mosaicVersion: mosaicVersion,
            mosaicBuild: Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "",
            capabilities: [.healthSnapshot, .aotInventory, .diagnosticsBundle, .applicationInventory, .performanceSampling]
        )
    }

    private func healthIssues(
        runtime: [String: Any],
        aotRecords: [DeviceLabAOTRecord],
        technical: DeviceLabTechnicalInfo
    ) -> [DeviceLabHealthIssue] {
        var issues: [DeviceLabHealthIssue] = []
        for record in aotRecords where record.state != .ready {
            let severity: DeviceLabHealthSeverity
            switch record.state {
            case .missing, .stale: severity = .warning
            case .incomplete, .corrupt, .incompatible, .unknown: severity = .error
            case .ready: continue
            }
            issues.append(DeviceLabHealthIssue(
                severity: severity,
                category: "aot",
                code: record.state.rawValue,
                subject: record.applicationIdentifier,
                message: "\(record.applicationName): AOT image is \(record.state.rawValue).",
                remediation: record.reason.isEmpty
                    ? "Regenerate the AOT image before the next experiment."
                    : record.reason
            ))
        }

        let quarantined = int(runtime["runnerSlotsNeedsSanitization"])
        if quarantined > 0 {
            issues.append(DeviceLabHealthIssue(
                severity: .critical,
                category: "runner",
                code: "needs-sanitization",
                subject: "\(quarantined) slot(s)",
                message: "One or more runner identities are quarantined after an ambiguous termination.",
                remediation: "Do not reuse these slots until termination is authoritative and sanitization completes."
            ))
        }
        let inaccessible = int(runtime["runnerSlotsPackagingInaccessible"])
        if inaccessible > 0 {
            issues.append(DeviceLabHealthIssue(
                severity: .error,
                category: "runner",
                code: "packaging-inaccessible",
                subject: "\(inaccessible) slot(s)",
                message: "Runner extensions or app-group containers are missing/inaccessible.",
                remediation: "Rebuild/sign the mobile package with the expected runner slots and app-group entitlements."
            ))
        }
        if !bool(runtime["strictRunnerIsolation"]) {
            issues.append(DeviceLabHealthIssue(
                severity: .warning,
                category: "sandbox",
                code: "legacy-runner-isolation",
                message: "Strict per-slot runner isolation is unavailable; Mosaic may be using the legacy shared runner identity.",
                remediation: "Install a build provisioned with all isolated runner slot app groups."
            ))
        }
        let rejectedPacks = int(runtime["rejectedSupportPacks"])
        if rejectedPacks > 0 {
            issues.append(DeviceLabHealthIssue(
                severity: .error,
                category: "compatibility",
                code: "rejected-support-pack",
                subject: "\(rejectedPacks) pack(s)",
                message: "One or more active compatibility-pack files failed runtime validation.",
                remediation: "Inspect or remove the rejected pack before comparing experiment results."
            ))
        }
        if technical.storageAvailableBytes >= 0,
           technical.storageAvailableBytes < 1_073_741_824 {
            issues.append(DeviceLabHealthIssue(
                severity: .warning,
                category: "storage",
                code: "low-space",
                message: "Less than 1 GiB of device storage is available.",
                remediation: "Free storage before rebuilding large AOT images or collecting trace artifacts."
            ))
        }
        if technical.thermalState == "serious" {
            issues.append(DeviceLabHealthIssue(
                severity: .warning,
                category: "performance",
                code: "thermal-serious",
                message: "The device is thermally constrained; performance measurements may be misleading.",
                remediation: "Let the device cool before comparing launch or rendering performance."
            ))
        } else if technical.thermalState == "critical" {
            issues.append(DeviceLabHealthIssue(
                severity: .critical,
                category: "performance",
                code: "thermal-critical",
                message: "The device is in a critical thermal state.",
                remediation: "Stop performance experiments until the thermal state returns to nominal/fair."
            ))
        }
        return issues
    }

    private var persistentDeviceID: UUID {
        let defaults = UserDefaults.standard
        if let value = defaults.string(forKey: Self.deviceIDDefaultsKey),
           let identifier = UUID(uuidString: value) {
            return identifier
        }
        let identifier = UUID()
        defaults.set(identifier.uuidString, forKey: Self.deviceIDDefaultsKey)
        return identifier
    }

    private var serviceName: String {
        let name = UIDevice.current.name.trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty ? "Mosaic Device" : String(name.prefix(63))
    }

    private var mosaicVersion: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0"
    }

    private var deviceClass: DeviceLabDeviceClass {
        #if targetEnvironment(simulator)
        return .simulator
        #else
        switch UIDevice.current.userInterfaceIdiom {
        case .phone: return .iPhone
        case .pad: return .iPad
        case .vision: return .vision
        default: return .unknown
        }
        #endif
    }

    private var modelIdentifier: String {
        var value = utsname()
        uname(&value)
        return withUnsafePointer(to: &value.machine) { pointer in
            pointer.withMemoryRebound(to: CChar.self, capacity: 1) { String(cString: $0) }
        }
    }

    private var machineArchitecture: String {
        #if arch(arm64)
        return "arm64"
        #elseif arch(x86_64)
        return "x86_64"
        #else
        return modelIdentifier
        #endif
    }

    private func sysctlString(_ name: String) -> String {
        var size = 0
        guard sysctlbyname(name, nil, &size, nil, 0) == 0, size > 1, size < 4096 else { return "" }
        var bytes = [CChar](repeating: 0, count: size)
        guard sysctlbyname(name, &bytes, &size, nil, 0) == 0 else { return "" }
        return String(cString: bytes)
    }

    private func storageCapacity() -> (total: Int64, available: Int64) {
        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        guard let values = try? home.resourceValues(forKeys: [
            .volumeTotalCapacityKey,
            .volumeAvailableCapacityForImportantUsageKey,
        ]) else { return (-1, -1) }
        return (
            Int64(values.volumeTotalCapacity ?? -1),
            values.volumeAvailableCapacityForImportantUsage ?? -1
        )
    }

    private var batteryStateName: String? {
        switch UIDevice.current.batteryState {
        case .unknown: return nil
        case .unplugged: return "unplugged"
        case .charging: return "charging"
        case .full: return "full"
        @unknown default: return nil
        }
    }

    private func thermalStateName(_ state: ProcessInfo.ThermalState) -> String {
        switch state {
        case .nominal: return "nominal"
        case .fair: return "fair"
        case .serious: return "serious"
        case .critical: return "critical"
        @unknown default: return "unknown"
        }
    }

    private func int(_ value: Any?) -> Int {
        (value as? NSNumber)?.intValue ?? 0
    }

    private func uint64(_ value: Any?) -> UInt64 {
        (value as? NSNumber)?.uint64Value ?? 0
    }

    private func bool(_ value: Any?) -> Bool {
        (value as? NSNumber)?.boolValue ?? false
    }
}

private enum DeviceLabMobileError: LocalizedError {
    case serviceUnavailable

    var errorDescription: String? {
        "Mosaic Device Lab service is unavailable."
    }
}
