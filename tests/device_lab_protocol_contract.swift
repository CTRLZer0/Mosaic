/*
 * Mosaic — Device Lab protocol contract test.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
import Foundation

private enum ContractFailure: Error, CustomStringConvertible {
    case failed(String)
    var description: String {
        switch self { case .failed(let message): message }
    }
}

private func require(_ condition: @autoclosure () throws -> Bool, _ message: String) throws {
    if try !condition() { throw ContractFailure.failed(message) }
}

private func expectProtocolError(
    _ expected: DeviceLabProtocolError,
    _ operation: () throws -> Void
) throws {
    do {
        try operation()
        throw ContractFailure.failed("expected \(expected) but operation succeeded")
    } catch let error as DeviceLabProtocolError {
        switch (expected, error) {
        case (.malformedFrame, .malformedFrame),
             (.invalidMagic, .invalidMagic),
             (.unsupportedVersion, .unsupportedVersion),
             (.payloadTooLarge, .payloadTooLarge),
             (.invalidSecurePayload, .invalidSecurePayload),
             (.unexpectedSequence, .unexpectedSequence):
            return
        default:
            throw ContractFailure.failed("expected \(expected), received \(error)")
        }
    }
}

private func framingContracts() throws {
    let first = try DeviceLabWireCodec.encode(
        DeviceLabFrame(type: .pairingHello, payload: Data("hello".utf8))
    )
    let second = try DeviceLabWireCodec.encode(
        DeviceLabFrame(type: .close)
    )

    var partial = Data(first.prefix(13))
    try require(try DeviceLabWireCodec.decodeAvailable(from: &partial).isEmpty,
                "partial header must remain buffered")
    try require(partial.count == 13, "partial decoder consumed incomplete bytes")
    partial.append(first.dropFirst(13))
    let completed = try DeviceLabWireCodec.decodeAvailable(from: &partial)
    try require(completed.count == 1, "fragmented frame did not decode")
    try require(completed[0].payload == Data("hello".utf8), "fragmented payload changed")
    try require(partial.isEmpty, "decoded frame left stale bytes")

    var coalesced = first + second
    let frames = try DeviceLabWireCodec.decodeAvailable(from: &coalesced)
    try require(frames.count == 2, "coalesced frames were not decoded together")
    try require(frames[0].type == .pairingHello && frames[1].type == .close,
                "coalesced frame ordering changed")
    try require(coalesced.isEmpty, "coalesced decoder left stale bytes")

    var repeated = first + first + second
    let repeatedFrames = try DeviceLabWireCodec.decodeAvailable(from: &repeated)
    try require(repeatedFrames.count == 3,
                "decoder failed after removing a frame with a non-zero Data start index")
    try require(repeatedFrames[0].payload == Data("hello".utf8) &&
                repeatedFrames[1].payload == Data("hello".utf8),
                "repeated coalesced payload changed")
    try require(repeated.isEmpty, "repeated coalesced decoder left stale bytes")

    var split = Data(first)
    split.append(second.prefix(17))
    let firstSplitFrames = try DeviceLabWireCodec.decodeAvailable(from: &split)
    try require(firstSplitFrames.count == 1 && split.count == 17,
                "decoder did not retain a fragmented frame after consuming a prior frame")
    split.append(second.dropFirst(17))
    let secondSplitFrames = try DeviceLabWireCodec.decodeAvailable(from: &split)
    try require(secondSplitFrames.count == 1 && secondSplitFrames[0].type == .close,
                "decoder did not resume a fragmented frame after a prior frame")
    try require(split.isEmpty, "fragmented follow-up frame left stale bytes")

    try expectProtocolError(.malformedFrame) {
        _ = try DeviceLabWireCodec.encode(
            DeviceLabFrame(type: .close, flags: 1)
        )
    }

    var invalidFlags = first
    invalidFlags[14] = 1
    var invalidFlagsBuffer = invalidFlags
    try expectProtocolError(.malformedFrame) {
        _ = try DeviceLabWireCodec.decodeAvailable(from: &invalidFlagsBuffer)
    }

    var invalidReserved = first
    invalidReserved[28] = 1
    var invalidReservedBuffer = invalidReserved
    try expectProtocolError(.malformedFrame) {
        _ = try DeviceLabWireCodec.decodeAvailable(from: &invalidReservedBuffer)
    }

    var invalidMagic = first
    invalidMagic[0] ^= 0xff
    var invalidMagicBuffer = invalidMagic
    try expectProtocolError(.invalidMagic) {
        _ = try DeviceLabWireCodec.decodeAvailable(from: &invalidMagicBuffer)
    }
}

private func secureSessionContracts() throws {
    let desktop = DeviceLabSecureSession(
        role: .desktop,
        instanceID: UUID(uuidString: "11111111-1111-1111-1111-111111111111")!
    )
    let mobile = DeviceLabSecureSession(
        role: .mobile,
        instanceID: UUID(uuidString: "22222222-2222-2222-2222-222222222222")!
    )
    let desktopHello = desktop.makeHello(displayName: "Studio", mosaicVersion: "1")
    let mobileHello = mobile.makeHello(displayName: "iPad", mosaicVersion: "1")
    let desktopCode = try desktop.accept(peer: mobileHello)
    let mobileCode = try mobile.accept(peer: desktopHello)
    try require(desktopCode == mobileCode, "pairing verification codes differ")
    try require(desktopCode.count == 6 && desktopCode.allSatisfy(\.isNumber),
                "verification code is not six decimal digits")

    let clear = Data("authenticated payload".utf8)
    let desktopPacket = try desktop.seal(type: .ping, requestID: 77, payload: clear)
    let onMobile = try mobile.open(desktopPacket)
    try require(onMobile.sequence == 0, "first receive sequence is not zero")
    try require(onMobile.type == .ping && onMobile.requestID == 77 && onMobile.payload == clear,
                "desktop to mobile envelope changed")

    try expectProtocolError(.invalidSecurePayload) {
        _ = try mobile.open(desktopPacket)
    }

    let mobilePacket = try mobile.seal(type: .pong, requestID: 77)
    let onDesktop = try desktop.open(mobilePacket)
    try require(onDesktop.type == .pong && onDesktop.requestID == 77,
                "mobile to desktop envelope changed")

    var tampered = try desktop.seal(type: .ping, requestID: 78)
    tampered[tampered.count / 2] ^= 0x01
    try expectProtocolError(.invalidSecurePayload) {
        _ = try mobile.open(tampered)
    }
}

@main
private struct DeviceLabProtocolContract {
    static func main() throws {
        try framingContracts()
        try secureSessionContracts()
        print("device lab protocol contracts: ok")
    }
}
