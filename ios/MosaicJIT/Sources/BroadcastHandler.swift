import Foundation
import ReplayKit
import StikJIT

let appGroupIdentifier = "group.dev.mosaic.shared"

final class BroadcastHandler: RPBroadcastSampleHandler {
    private enum State: String {
        case preparing
        case attached
        case attachedNoScript = "attached-noscript"
        case done
        case error
    }

    private var containerURL: URL?

    override func broadcastStarted(withSetupInfo setupInfo: [String: NSObject]?) {
        guard let container = FileManager.default.containerURL(
            forSecurityApplicationGroupIdentifier: appGroupIdentifier
        ) else {
            finishWithError("App Group non disponibile")
            return
        }
        containerURL = container
        writeState(container: container, state: .preparing, detail: "")

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            self?.runActivation(container: container)
        }
    }

    private func runActivation(container: URL) {
        let requestURL = container.appendingPathComponent("jit-request.json")
        guard let requestData = try? Data(contentsOf: requestURL),
              let json = try? JSONSerialization.jsonObject(with: requestData)
                  as? [String: Any],
              let version = (json["protocolVersion"] as? NSNumber)?.uint32Value,
              version == 1,
              let targetPID = (json["targetPID"] as? NSNumber)?.int32Value else {
            finishWithError("Richiesta JIT assente o non valida", container: container)
            return
        }

        let pairingURL = container.appendingPathComponent("pairingFile.plist")
        guard FileManager.default.fileExists(atPath: pairingURL.path) else {
            finishWithError("Pairing file non trovato nel contenitore condiviso",
                            container: container)
            return
        }

        let library = FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0]
        let stikDirectory = library.appendingPathComponent("StikJIT")
        let temporaryPairing = library.appendingPathComponent("pairingFile.plist")
        try? FileManager.default.removeItem(at: temporaryPairing)
        do {
            try FileManager.default.copyItem(at: pairingURL, to: temporaryPairing)
        } catch {
            finishWithError("Copia pairing non riuscita: \(error.localizedDescription)",
                            container: container)
            return
        }
        defer {
            try? FileManager.default.removeItem(at: temporaryPairing)
        }

        let paths = DDIPaths.default(in: stikDirectory)

        do {
            try StikJIT.enableJIT(
                targetPID: targetPID,
                pairingFile: temporaryPairing,
                ddiPaths: paths,
                script: .universal,
                forceScript: false,
                preparationProgress: { [weak self] stage in
                    let text: String
                    switch stage {
                    case .checkingReachability:
                        text = "verifica raggiungibilità tunnel…"
                    case .checkingDDI:
                        text = "verifica Developer Disk Image…"
                    case .downloadingDDI(let fraction, let status):
                        text = String(format: "download DDI %0.f%% — %@",
                                      fraction * 100, status)
                    case .mountingDDI(let fraction):
                        text = String(format: "mount DDI %0.f%%", fraction * 100)
                    case .verifyingDDI:
                        text = "verifica mount DDI…"
                    case .ready:
                        text = "servizi pronti"
                    @unknown default:
                        text = "\(stage)"
                    }
                    NSLog("[MosaicJIT] \(text)")
                    self?.writeState(container: container,
                                     state: .preparing,
                                     detail: text)
                },
                progress: { [weak self] line in
                    NSLog("[MosaicJIT] \(line)")
                    if line.hasPrefix("Running universal.js") {
                        self?.writeState(container: container,
                                         state: .attached,
                                         detail: line)
                    } else if line.contains("TXM is not present") {
                        self?.writeState(container: container,
                                         state: .attachedNoScript,
                                         detail: line)
                    }
                }
            )
        } catch {
            finishWithError("enableJIT non riuscito: \(error.localizedDescription)",
                            container: container)
            return
        }

        writeState(container: container, state: .done, detail: "enabled")
        finishBroadcastWithError(NSError(
            domain: "dev.mosaic.jit",
            code: 0,
            userInfo: [NSLocalizedDescriptionKey: "JIT attivato"]
        ))
    }

    private func writeState(container: URL, state: State, detail: String) {
        let status: [String: Any] = [
            "state": state.rawValue,
            "detail": detail,
            "date": ISO8601DateFormatter().string(from: Date()),
        ]
        if let data = try? JSONSerialization.data(withJSONObject: status) {
            try? data.write(to: container.appendingPathComponent("jit-status.json"),
                            options: .atomic)
        }
    }

    private func finishWithError(_ message: String, container: URL? = nil) {
        NSLog("[MosaicJIT] error: \(message)")
        if let container {
            writeState(container: container, state: .error, detail: message)
        }
        finishBroadcastWithError(NSError(
            domain: "dev.mosaic.jit",
            code: 1,
            userInfo: [NSLocalizedDescriptionKey: message]
        ))
    }
}
