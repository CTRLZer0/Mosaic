/*
 * Mosaic — Foundation Swift desktop compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: macOS-only Foundation Swift ABI required by desktop guests.
 *
 * This source is compiled with `-module-abi-name Foundation`. Do not change
 * stored-property order: macOS Foundation.AffineTransform is six consecutive
 * CGFloat values (48 bytes on arm64).
 */

import CoreGraphics

public struct AffineTransform {
    public var m11: CGFloat
    public var m12: CGFloat
    public var m21: CGFloat
    public var m22: CGFloat
    public var tX: CGFloat
    public var tY: CGFloat

    public init(
        m11: CGFloat,
        m12: CGFloat,
        m21: CGFloat,
        m22: CGFloat,
        tX: CGFloat,
        tY: CGFloat
    ) {
        self.m11 = m11
        self.m12 = m12
        self.m21 = m21
        self.m22 = m22
        self.tX = tX
        self.tY = tY
    }

    public init(translationByX x: CGFloat, byY y: CGFloat) {
        self.init(m11: 1, m12: 0, m21: 0, m22: 1, tX: x, tY: y)
    }

    public func _bridgeToObjectiveC() -> NSAffineTransform {
        MosaicFoundationCreateAffineTransform(m11, m12, m21, m22, tX, tY)
    }
}
