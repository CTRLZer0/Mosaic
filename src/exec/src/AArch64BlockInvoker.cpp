/*
 * Mosaic — AArch64 translated-block invocation primitive.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/AArch64BlockInvoker.h>

#include <cstddef>
#include <cstdint>

namespace mosaic::exec {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

#if defined(__aarch64__)
struct InvocationFrame {
    std::array<uint64_t, kAArch64GuestGPRCount> gpr{};
    uint64_t guestAddressBias = 0;
    uint64_t dynamicTarget = 0;
};

static_assert(offsetof(InvocationFrame, gpr) == 0);
static_assert(offsetof(InvocationFrame, guestAddressBias) == 128);
static_assert(offsetof(InvocationFrame, dynamicTarget) == 136);
#endif

}  // namespace

core::Status AArch64BlockInvoker::invoke(const void* executableCode, size_t codeSize,
                                         AArch64ExecutionState& state) const {
    if (executableCode == nullptr || codeSize == 0 || (codeSize & 3U) != 0U ||
        (reinterpret_cast<uintptr_t>(executableCode) & 3U) != 0U) {
        return invalid("AArch64 translated block address or size is invalid");
    }

#if !defined(__aarch64__)
    (void)state;
    return core::Status::error(core::StatusCode::Unsupported,
                               "AArch64 translated blocks require an AArch64 host");
#else
    InvocationFrame frame;
    frame.gpr = state.gpr;
    frame.guestAddressBias = state.guestAddressBias;

    // X25 is translated value scratch. X26/X27 are private to the invocation
    // thunk and X28 carries the shared guest->host address bias. X18 remains
    // untouched because Apple reserves it. Declaring callee-saved X25-X28 as
    // clobbered makes the host compiler preserve its own values around this
    // non-standard translated-fragment call boundary.
    __asm__ volatile(
        "mov x26, %[frame]\n"
        "mov x27, %[code]\n"
        "ldp x0,  x1,  [x26, #0]\n"
        "ldp x2,  x3,  [x26, #16]\n"
        "ldp x4,  x5,  [x26, #32]\n"
        "ldp x6,  x7,  [x26, #48]\n"
        "ldp x8,  x9,  [x26, #64]\n"
        "ldp x10, x11, [x26, #80]\n"
        "ldp x12, x13, [x26, #96]\n"
        "ldp x14, x15, [x26, #112]\n"
        "ldr x28, [x26, #128]\n"
        "mov x16, xzr\n"
        "blr x27\n"
        "stp x0,  x1,  [x26, #0]\n"
        "stp x2,  x3,  [x26, #16]\n"
        "stp x4,  x5,  [x26, #32]\n"
        "stp x6,  x7,  [x26, #48]\n"
        "stp x8,  x9,  [x26, #64]\n"
        "stp x10, x11, [x26, #80]\n"
        "stp x12, x13, [x26, #96]\n"
        "stp x14, x15, [x26, #112]\n"
        "str x16, [x26, #136]\n"
        :
        : [frame] "r"(&frame), [code] "r"(executableCode)
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7",
          "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x25", "x26", "x27", "x28", "x30",
          "cc", "memory");

    state.gpr = frame.gpr;
    state.dynamicTarget = frame.dynamicTarget;
    return core::Status::ok();
#endif
}

}  // namespace mosaic::exec
