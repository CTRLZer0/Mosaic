/*
 * Mosaic — runner bridge for precompiled translated carriers.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: dynamically loads the executor-only MTR framework and delegates an
 * already-loaded signed carrier to it. No decoder/compiler/codegen is present
 * in this runner-side bridge; every uncovered PC fails closed.
 */

import Darwin
import Foundation
import MachO

private let mosaicTranslatedReturned: Int32 = 0
private let mosaicTranslatedRuntimeExit: Int32 = 1
private let mosaicTranslatedAOTCoverageFailure: Int32 = 2
private let mosaicTranslatedStepLimit: Int32 = 3
private let mosaicTranslatedRuntimeError: Int32 = 4

private let mosaicTranslatedResultSize = 288
private let mosaicTranslatedResultAlignment = 8
private let mosaicTranslatedMessageOffset = 32

private typealias MosaicTranslatedCarrierProbe = @convention(c) (
    UnsafeRawPointer?
) -> Int32

private typealias MosaicTranslatedCarrierRun = @convention(c) (
    UnsafeRawPointer?,
    Int32,
    UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
    UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
    UnsafeMutableRawPointer?
) -> Int32

private struct MosaicTranslatedRuntimeFunctions {
    let handle: UnsafeMutableRawPointer
    let probe: MosaicTranslatedCarrierProbe
    let run: MosaicTranslatedCarrierRun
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

private func mosaicLoadedImageHeader(for executablePath: String) -> UnsafeRawPointer? {
    let canonicalTarget = mosaicCanonicalPath(executablePath)
    for index in 0..<_dyld_image_count() {
        guard let imageName = _dyld_get_image_name(index),
              let imageHeader = _dyld_get_image_header(index),
              mosaicCanonicalPath(String(cString: imageName)) == canonicalTarget
        else { continue }
        return UnsafeRawPointer(imageHeader)
    }
    return nil
}

private func mosaicTranslatedRuntimeFunctions() throws -> MosaicTranslatedRuntimeFunctions {
    let executable = Bundle.main.bundleURL
        .appendingPathComponent("Frameworks/MTR.framework/MTR").path
    guard FileManager.default.fileExists(atPath: executable) else {
        throw NSError(
            domain: "dev.mosaic.translated-runtime",
            code: 1,
            userInfo: [NSLocalizedDescriptionKey:
                "Runtime AOT tradotto non incorporato nella runner (MTR.framework)."]
        )
    }
    guard let handle = dlopen(executable, RTLD_NOW | RTLD_LOCAL) else {
        let reason = dlerror().map { String(cString: $0) }
            ?? "dyld non ha fornito dettagli"
        throw NSError(
            domain: "dev.mosaic.translated-runtime",
            code: 2,
            userInfo: [NSLocalizedDescriptionKey:
                "Impossibile caricare MTR.framework: \(reason)"]
        )
    }
    guard let probeSymbol = dlsym(handle, "mosaic_translated_carrier_probe"),
          let runSymbol = dlsym(handle, "mosaic_translated_carrier_run")
    else {
        let reason = dlerror().map { String(cString: $0) }
            ?? "simboli runtime mancanti"
        throw NSError(
            domain: "dev.mosaic.translated-runtime",
            code: 3,
            userInfo: [NSLocalizedDescriptionKey:
                "MTR.framework non espone il contratto executor richiesto: \(reason)"]
        )
    }
    _ = dlerror()
    return MosaicTranslatedRuntimeFunctions(
        handle: handle,
        probe: unsafeBitCast(probeSymbol, to: MosaicTranslatedCarrierProbe.self),
        run: unsafeBitCast(runSymbol, to: MosaicTranslatedCarrierRun.self)
    )
}

private func mosaicReadInt32(_ buffer: UnsafeMutableRawPointer, offset: Int) -> Int32 {
    buffer.advanced(by: offset).load(as: Int32.self)
}

private func mosaicReadUInt64(_ buffer: UnsafeMutableRawPointer, offset: Int) -> UInt64 {
    buffer.advanced(by: offset).load(as: UInt64.self)
}

private func mosaicTranslatedMessage(_ buffer: UnsafeMutableRawPointer) -> String {
    String(cString: buffer.advanced(by: mosaicTranslatedMessageOffset)
        .assumingMemoryBound(to: CChar.self))
}

enum MosaicTranslatedRuntimeBridge {
    /// Returns nil when the loaded image is a normal native guest. A non-nil
    /// value is a completed translated guest exit code. Any AOT coverage gap,
    /// unsupported ABI transition or executor failure throws and aborts launch.
    static func runIfCarrier(
        executablePath: String,
        argumentStrings: [String],
        environment: UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?
    ) throws -> Int32? {
        guard let imageHeader = mosaicLoadedImageHeader(for: executablePath) else {
            throw NSError(
                domain: "dev.mosaic.translated-runtime",
                code: 4,
                userInfo: [NSLocalizedDescriptionKey:
                    "dyld ha caricato il guest ma la sua immagine non è enumerabile."]
            )
        }

        let functions = try mosaicTranslatedRuntimeFunctions()
        guard functions.probe(imageHeader) != 0 else { return nil }

        var arguments: [UnsafeMutablePointer<CChar>?] = []
        arguments.reserveCapacity(argumentStrings.count + 1)
        for value in argumentStrings {
            guard let duplicated = strdup(value) else {
                for argument in arguments { free(argument) }
                throw NSError(
                    domain: "dev.mosaic.translated-runtime",
                    code: 5,
                    userInfo: [NSLocalizedDescriptionKey:
                        "Memoria insufficiente durante la preparazione argv AOT."]
                )
            }
            arguments.append(duplicated)
        }
        defer {
            for argument in arguments { free(argument) }
        }
        arguments.append(nil)

        let result = UnsafeMutableRawPointer.allocate(
            byteCount: mosaicTranslatedResultSize,
            alignment: mosaicTranslatedResultAlignment
        )
        result.initializeMemory(as: UInt8.self, repeating: 0,
                                count: mosaicTranslatedResultSize)
        defer { result.deallocate() }

        let runtimeStatus = arguments.withUnsafeMutableBufferPointer { buffer in
            functions.run(
                imageHeader,
                Int32(argumentStrings.count),
                buffer.baseAddress,
                environment,
                result
            )
        }
        let stopReason = mosaicReadInt32(result, offset: 0)
        let exitCode = mosaicReadInt32(result, offset: 4)
        let guestPC = mosaicReadUInt64(result, offset: 8)
        let runtimeValue = mosaicReadUInt64(result, offset: 16)
        let executedBlocks = mosaicReadUInt64(result, offset: 24)
        let message = mosaicTranslatedMessage(result)

        if runtimeStatus != 0 || stopReason == mosaicTranslatedRuntimeError {
            throw NSError(
                domain: "dev.mosaic.translated-runtime",
                code: 6,
                userInfo: [NSLocalizedDescriptionKey:
                    "Executor AOT fallito: \(message)"]
            )
        }

        switch stopReason {
        case mosaicTranslatedReturned:
            return exitCode

        case mosaicTranslatedAOTCoverageFailure:
            throw NSError(
                domain: "dev.mosaic.translated-runtime",
                code: 7,
                userInfo: [NSLocalizedDescriptionKey: String(
                    format: "AOT coverage failure a guest PC 0x%llx dopo %llu blocchi. %@",
                    guestPC, executedBlocks, message
                )]
            )

        case mosaicTranslatedRuntimeExit:
            throw NSError(
                domain: "dev.mosaic.translated-runtime",
                code: 8,
                userInfo: [NSLocalizedDescriptionKey: String(
                    format: "Transizione ABI x86-64 non ancora gestita a PC 0x%llx (value=0x%llx). %@",
                    guestPC, runtimeValue, message
                )]
            )

        case mosaicTranslatedStepLimit:
            throw NSError(
                domain: "dev.mosaic.translated-runtime",
                code: 9,
                userInfo: [NSLocalizedDescriptionKey: String(
                    format: "Limite di esecuzione AOT raggiunto a PC 0x%llx dopo %llu blocchi.",
                    guestPC, executedBlocks
                )]
            )

        default:
            throw NSError(
                domain: "dev.mosaic.translated-runtime",
                code: 10,
                userInfo: [NSLocalizedDescriptionKey:
                    "Executor AOT ha restituito uno stop reason sconosciuto (\(stopReason))."]
            )
        }
    }
}
