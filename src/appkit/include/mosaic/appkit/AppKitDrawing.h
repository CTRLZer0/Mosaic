/*
 * Mosaic - host-neutral AppKit drawing object queries.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Foundation's NSString/NSAttributedString drawing methods consume AppKit
 * color/font attribute objects. These accessors keep object-layout knowledge
 * inside the AppKit compatibility layer so the text bridge stays reusable by
 * other host presenters.
 */
#pragma once

#include <cstdint>
#include <string>

namespace mosaic::appkit {

bool appKitColorComponents(uint64_t objectToken, double components[4]);
bool appKitFontMetrics(uint64_t objectToken, double& fontSize, int& fontWeight,
                       std::string& fontFamily);

}  // namespace mosaic::appkit
