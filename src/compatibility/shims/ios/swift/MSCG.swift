/*
 * Mosaic — Swift CoreGraphics desktop compatibility delta.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Compiled with -module-abi-name CoreGraphics. The surrounding MSCG facade
 * re-exports Apple's iOS libswiftCoreGraphics and this file adds only the
 * verified macOS-only API surface required by desktop guests.
 */
import CoreGraphics

public extension CGColor {
    static var black: CGColor {
        CGColor(gray: 0.0, alpha: 1.0)
    }

    static var white: CGColor {
        CGColor(gray: 1.0, alpha: 1.0)
    }
}
