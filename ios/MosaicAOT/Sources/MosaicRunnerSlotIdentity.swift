/*
 * Mosaic — signed runner-slot identity.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: derives the immutable slot sandbox from the appex bundle identifier
 * and validates generation-bound host requests against that identity.
 * Changelog:
 * - 2026-08-29: bound generation transport keys before using them as filenames.
 * - 2026-08-29: initial strict slot/request validation contract.
 */

import Foundation

struct MosaicRunnerSlotIdentity: Sendable {
    static let slotCount = 4
    static let extensionPrefix = "dev.mosaic.Mobile.MosaicAOT.Slot"
    static let legacyExtensionIdentifier = "dev.mosaic.Mobile.MosaicAOT"
    static let groupPrefix = "group.dev.mosaic.runner.slot"
    static let maximumTransportKeyLength = 160

    let slotIndex: Int
    private let usesLegacySharedGroup: Bool

    init(slotIndex: Int, usesLegacySharedGroup: Bool = false) {
        self.slotIndex = slotIndex
        self.usesLegacySharedGroup = usesLegacySharedGroup
    }

    var extensionIdentifier: String {
        "\(Self.extensionPrefix)\(slotIndex)"
    }

    var appGroupIdentifier: String {
        usesLegacySharedGroup ? "group.dev.mosaic.shared" : "\(Self.groupPrefix)\(slotIndex)"
    }

    static func current(bundle: Bundle = .main) -> MosaicRunnerSlotIdentity? {
        guard let identifier = bundle.bundleIdentifier,
              identifier.hasPrefix(extensionPrefix) || identifier == legacyExtensionIdentifier
        else { return nil }
        if identifier == legacyExtensionIdentifier {
            return Self(slotIndex: 0, usesLegacySharedGroup: true)
        }
        let suffix = identifier.dropFirst(extensionPrefix.count)
        guard let slot = Int(suffix),
              slot >= 0, slot < slotCount,
              identifier == "\(extensionPrefix)\(slot)"
        else { return nil }
        return MosaicRunnerSlotIdentity(slotIndex: slot)
    }

    func validate(request: [AnyHashable: Any]) -> UInt64? {
        guard let requestedSlot = Self.integer(request["runnerSlot"]),
              requestedSlot == UInt64(slotIndex),
              let generation = Self.integer(request["runnerGeneration"]),
              generation > 0,
              let requestID = request["requestID"] as? String,
              Self.validateTransportKey(requestID,
                                        expectedSlot: slotIndex,
                                        generation: generation)
        else { return nil }
        return generation
    }

    private static func integer(_ value: Any?) -> UInt64? {
        if let number = value as? NSNumber {
            let signed = number.int64Value
            return signed >= 0 ? UInt64(signed) : nil
        }
        if let value = value as? UInt64 { return value }
        if let value = value as? UInt { return UInt64(value) }
        if let value = value as? Int, value >= 0 { return UInt64(value) }
        return nil
    }

    private static func validateTransportKey(_ key: String,
                                             expectedSlot: Int,
                                             generation: UInt64) -> Bool {
        let prefix = "s\(expectedSlot)-g\(generation)-"
        guard key.hasPrefix(prefix),
              key.count > prefix.count,
              key.count <= maximumTransportKeyLength
        else { return false }
        let suffix = key.dropFirst(prefix.count)
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "._-"))
        return suffix.unicodeScalars.allSatisfy { allowed.contains($0) }
    }
}
