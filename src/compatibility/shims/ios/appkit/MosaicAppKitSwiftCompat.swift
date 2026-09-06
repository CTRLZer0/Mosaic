/*
 * Mosaic — Swift overlay ABI for desktop AppKit contracts on iOS.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
import Foundation
import CoreGraphics

public protocol _AppKitKitNumericRawRepresentable: Comparable, RawRepresentable
where RawValue: Comparable & Numeric {}

extension _AppKitKitNumericRawRepresentable {
    public static func < (lhs: Self, rhs: Self) -> Bool { lhs.rawValue < rhs.rawValue }
    public static func + (lhs: Self, rhs: Self.RawValue) -> Self { Self(rawValue: lhs.rawValue + rhs)! }
    public static func + (lhs: Self.RawValue, rhs: Self) -> Self { Self(rawValue: lhs + rhs.rawValue)! }
    public static func - (lhs: Self, rhs: Self.RawValue) -> Self { Self(rawValue: lhs.rawValue - rhs)! }
    public static func - (lhs: Self, rhs: Self) -> Self.RawValue { lhs.rawValue - rhs.rawValue }
    public static func += (lhs: inout Self, rhs: Self.RawValue) { lhs = lhs + rhs }
    public static func -= (lhs: inout Self, rhs: Self.RawValue) { lhs = lhs - rhs }
}

extension NSFontWeight: _AppKitKitNumericRawRepresentable {}
extension NSLayoutPriority: _AppKitKitNumericRawRepresentable {}
extension NSStackViewVisibilityPriority: _AppKitKitNumericRawRepresentable {}

public extension IndexPath {
    init(item: Int, section: Int) {
        self.init(indexes: [section, item])
    }

    var item: Int { count > 1 ? self[1] : 0 }
    var section: Int { count > 0 ? self[0] : 0 }
}

extension CGRect {
    public func fill(using operation: NSCompositingOperation) {
        // Drawing is routed by the Objective-C AppKit graphics facade. This
        // entry preserves the Swift overlay ABI; callers without a current
        // graphics context have the same no-op outcome as AppKit.
        _ = operation
    }
}

import UIKit
import DeveloperToolsSupport

extension NSColor {
    public convenience init(resource: DeveloperToolsSupport.ColorResource) {
        let color = UIColor(resource: resource)
        var red: CGFloat = 0
        var green: CGFloat = 0
        var blue: CGFloat = 0
        var alpha: CGFloat = 0
        if !color.getRed(&red, green: &green, blue: &blue, alpha: &alpha) {
            var white: CGFloat = 0
            color.getWhite(&white, alpha: &alpha)
            red = white
            green = white
            blue = white
        }
        self.init(mosaicRed: red, green: green, blue: blue, alpha: alpha)
    }
}

extension NSImage {
    public convenience init(resource: DeveloperToolsSupport.ImageResource) {
        self.init(mosaicUIImage: UIImage(resource: resource))
    }
}

public extension NSMenuItem {
    static func sectionHeader(title: String) -> NSMenuItem {
        sectionHeader(withTitle: title)
    }
}

public extension NSSound {
    static func beep() {
        NSBeep()
    }
}

public extension NSEvent {
    struct SpecialKey: RawRepresentable, Equatable, Hashable, Sendable {
        public let rawValue: Int

        public init(rawValue: Int) {
            self.rawValue = rawValue
        }

        public var unicodeScalar: Unicode.Scalar {
            Unicode.Scalar(rawValue) ?? Unicode.Scalar(0xFFFD)!
        }
    }

    var specialKey: SpecialKey? {
        guard let scalar = charactersIgnoringModifiers?.unicodeScalars.first else {
            return nil
        }
        let value = Int(scalar.value)
        guard (0xF700...0xF8FF).contains(value) else { return nil }
        return SpecialKey(rawValue: value)
    }
}

public extension NSEvent.SpecialKey {
    static let f10 = Self(rawValue: 0xF70D)
}
