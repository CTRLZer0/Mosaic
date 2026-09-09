// Mosaic — Windows-only host Objective-C runtime helpers.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::objc {

core::Status ensureWindowsHostClass(std::string_view className,
                                    std::string_view superclassName,
                                    void*& outClass);
void* createWindowsHostObject(void* hostClass);

}  // namespace mosaic::objc

#endif
