// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32) || defined(MOSAIC_TEST_WIN32_OPENGL_POLICY)

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64GuestExecutor.h>

namespace mosaic::runtime::detail {

struct Win32OpenGLClientArrayBinding {
    bool enabled = false;
    uint64_t guestAddress = 0;
    uintptr_t hostAddress = 0;
    size_t elementBytes = 0;
    size_t stride = 0;
};

struct Win32OpenGLGuestPolicyState {
    Win32OpenGLClientArrayBinding vertexArray;
    Win32OpenGLClientArrayBinding texCoordArray;
    size_t packAlignment = 4;
    size_t unpackAlignment = 4;
};

core::Status validateWin32OpenGLGuestCall(std::string_view symbol,
                                          const exec::AArch64GuestServiceCallFrame& frame,
                                          bool hasPointerArguments,
                                          Win32OpenGLGuestPolicyState& policy);

} // namespace mosaic::runtime::detail

#endif
