// Mosaic — StikJIT bridge for isolated runner processes.
// SPDX-License-Identifier: AGPL-3.0-only
import Foundation
import StikJIT

private func mosaicWriteMarker(_ path: String, _ value: String) {
    let url = URL(fileURLWithPath: path)
    try? FileManager.default.createDirectory(
        at: url.deletingLastPathComponent(),
        withIntermediateDirectories: true
    )
    try? Data(value.utf8).write(to: url, options: .atomic)
}

private func mosaicPreparationMessage(_ stage: StikJIT.PreparationStage) -> String {
    switch stage {
    case .checkingReachability:
        return "checking RSD reachability"
    case .checkingDDI:
        return "checking Developer Disk Image"
    case .downloadingDDI(let fraction, let status):
        return String(format: "downloading DDI %.0f%%: %@", fraction * 100.0, status)
    case .mountingDDI(let fraction):
        return String(format: "mounting DDI %.0f%%", fraction * 100.0)
    case .verifyingDDI:
        return "verifying Developer Disk Image"
    case .ready:
        return "device ready"
    }
}

@_cdecl("mosaic_stikjit_enable_for_process")
public func mosaicStikJITEnableForProcess(
    _ targetPID: Int32,
    _ pairingPathCString: UnsafePointer<CChar>?,
    _ armedMarkerCString: UnsafePointer<CChar>?,
    _ resultMarkerCString: UnsafePointer<CChar>?
) -> Int32 {
    guard targetPID > 0,
          let pairingPathCString,
          let armedMarkerCString,
          let resultMarkerCString
    else { return -1 }

    let pairingPath = String(cString: pairingPathCString)
    let armedMarker = String(cString: armedMarkerCString)
    let resultMarker = String(cString: resultMarkerCString)
    let pairingURL = URL(fileURLWithPath: pairingPath)

    guard #available(iOS 17.4, *) else {
        mosaicWriteMarker(resultMarker, "error: built-in StikJIT requires iOS 17.4 or later\n")
        return -4
    }
    guard FileManager.default.isReadableFile(atPath: pairingPath) else {
        mosaicWriteMarker(resultMarker, "error: pairing file missing or unreadable\n")
        return -2
    }

    let libraryURL = FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0]
    let cacheURL = libraryURL.appendingPathComponent("StikJIT", isDirectory: true)
    try? FileManager.default.createDirectory(at: cacheURL, withIntermediateDirectories: true)
    let ddiPaths = DDIPaths.default(in: cacheURL)
    var armed = false

    do {
        try StikJIT.enableJIT(
            targetPID: targetPID,
            pairingFile: pairingURL,
            ddiPaths: ddiPaths,
            script: .universal,
            forceScript: true,
            preparationProgress: { stage in
                NSLog("[MosaicJIT] prepare: %@", mosaicPreparationMessage(stage))
            },
            progress: { message in
                NSLog("[MosaicJIT] %@", message)
                if !armed && message.contains("attach_response =") {
                    armed = true
                    mosaicWriteMarker(armedMarker, "pid=\(targetPID)\n")
                }
            }
        )
        mosaicWriteMarker(resultMarker, "enabled pid=\(targetPID)\n")
        return 0
    } catch {
        mosaicWriteMarker(resultMarker, "error: \(error.localizedDescription)\n")
        return -3
    }
}
