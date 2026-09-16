// SPDX-License-Identifier: AGPL-3.0-only
#include "src/runtime/src/windows/Win32OpenGLGuestPolicy.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

#include <mosaic/exec/AArch64GuestExecutor.h>

namespace {
using mosaic::core::StatusCode;
using mosaic::exec::AArch64GuestMemoryRegion;
using mosaic::exec::AArch64GuestServiceCallFrame;
using mosaic::exec::GuestMemoryAccess;
using mosaic::runtime::detail::validateWin32OpenGLGuestCall;
using mosaic::runtime::detail::Win32OpenGLGuestPolicyState;

constexpr uint64_t kGuestBase = 0x100000;

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "OpenGL guest policy failure: " << message << '\n';
        std::exit(1);
    }
}
AArch64GuestServiceCallFrame makeFrame(std::array<uint8_t, 256>& backing,
                                       GuestMemoryAccess access = GuestMemoryAccess::Read |
                                                                  GuestMemoryAccess::Write) {
    static std::array<AArch64GuestMemoryRegion, 1> regions;
    regions[0] = {kGuestBase, backing.data(), backing.size(), access};
    AArch64GuestServiceCallFrame frame{};
    frame.memory = regions;
    return frame;
}

bool rejectedWith(const mosaic::core::Status& status, StatusCode code) {
    return !status && status.code == code;
}
} // namespace

int main() {
    std::array<uint8_t, 256> backing{};
    auto frame = makeFrame(backing);
    Win32OpenGLGuestPolicyState policy{};

    frame.generalPurpose[0] = kGuestBase + backing.size() - 1;
    auto status = validateWin32OpenGLGuestCall("glColor3fv", frame, true, policy);
    require(rejectedWith(status, StatusCode::InvalidArgument),
            "short fixed-size vector must be rejected");

    frame.generalPurpose[0] = kGuestBase;
    status = validateWin32OpenGLGuestCall("glColor3fv", frame, true, policy);
    require(static_cast<bool>(status), "complete fixed-size vector must be accepted");
    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 2;
    frame.generalPurpose[1] = kGuestBase + backing.size() - 4;
    status = validateWin32OpenGLGuestCall("glGenTextures", frame, true, policy);
    require(rejectedWith(status, StatusCode::InvalidArgument),
            "counted output must fit the full guest span");

    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 0x0DE1U;
    frame.generalPurpose[1] = 0;
    frame.generalPurpose[2] = 0x1908U;
    frame.generalPurpose[3] = 1;
    frame.generalPurpose[4] = 1;
    frame.generalPurpose[5] = 0;
    frame.generalPurpose[6] = 0x1908U;
    frame.generalPurpose[7] = 0x1401U;
    frame.stackPointer = kGuestBase + 128;
    const uint64_t oneByte = kGuestBase + backing.size() - 1;
    std::memcpy(backing.data() + 128, &oneByte, sizeof(oneByte));
    status = validateWin32OpenGLGuestCall("glTexImage2D", frame, true, policy);
    require(rejectedWith(status, StatusCode::InvalidArgument),
            "texture validation must cover all RGBA bytes");

    const uint64_t nullPixels = 0;
    std::memcpy(backing.data() + 128, &nullPixels, sizeof(nullPixels));
    status = validateWin32OpenGLGuestCall("glTexImage2D", frame, true, policy);
    require(static_cast<bool>(status), "null TexImage2D payload must remain legal");
    auto readOnly = makeFrame(backing, GuestMemoryAccess::Read);
    readOnly.generalPurpose[2] = 1;
    readOnly.generalPurpose[3] = 1;
    readOnly.generalPurpose[4] = 0x1908U;
    readOnly.generalPurpose[5] = 0x1401U;
    readOnly.generalPurpose[6] = kGuestBase;
    status = validateWin32OpenGLGuestCall("glReadPixels", readOnly, true, policy);
    require(rejectedWith(status, StatusCode::InvalidArgument),
            "readback requires writable guest memory");

    frame = makeFrame(backing);
    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 3;
    frame.generalPurpose[1] = 0x1406U;
    frame.generalPurpose[2] = 0;
    frame.generalPurpose[3] = kGuestBase + backing.size() - 4;
    status = validateWin32OpenGLGuestCall("glVertexPointer", frame, true, policy);
    require(rejectedWith(status, StatusCode::InvalidArgument),
            "client array setup must validate one complete element");

    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 0x0CF2U;
    frame.generalPurpose[1] = 8;
    status = validateWin32OpenGLGuestCall("glPixelStorei", frame, false, policy);
    require(rejectedWith(status, StatusCode::Unsupported),
            "unmodelled row-length state must fail closed");

    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 0xDEADU;
    frame.generalPurpose[1] = kGuestBase;
    status = validateWin32OpenGLGuestCall("glGetFloatv", frame, true, policy);
    require(rejectedWith(status, StatusCode::Unsupported),
            "unknown query result size must fail closed");

    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 0x0DE1U;
    frame.generalPurpose[3] = 1;
    frame.generalPurpose[4] = 2;
    frame.generalPurpose[6] = 0x1907U;
    frame.generalPurpose[7] = 0x1401U;
    frame.stackPointer = kGuestBase + 128;
    const uint64_t sixBytePixels = kGuestBase + backing.size() - 6;
    std::memcpy(backing.data() + 128, &sixBytePixels, sizeof(sixBytePixels));
    status = validateWin32OpenGLGuestCall("glTexImage2D", frame, true, policy);
    require(rejectedWith(status, StatusCode::InvalidArgument),
            "default unpack alignment must be included in texture bounds");

    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 0x0CF5U;
    frame.generalPurpose[1] = 1;
    status = validateWin32OpenGLGuestCall("glPixelStorei", frame, false, policy);
    require(static_cast<bool>(status) && policy.unpackAlignment == 1,
            "unpack alignment state must be tracked");
    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = 0x0DE1U;
    frame.generalPurpose[3] = 1;
    frame.generalPurpose[4] = 2;
    frame.generalPurpose[6] = 0x1907U;
    frame.generalPurpose[7] = 0x1401U;
    frame.stackPointer = kGuestBase + 128;
    status = validateWin32OpenGLGuestCall("glTexImage2D", frame, true, policy);
    require(static_cast<bool>(status),
            "alignment-one RGB texture should accept its exact six-byte payload");

    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = kGuestBase;
    status = validateWin32OpenGLGuestCall("glUnknownPointerCall", frame, true, policy);
    require(rejectedWith(status, StatusCode::Unsupported),
            "unknown pointer-bearing entry points must fail closed");

    status = validateWin32OpenGLGuestCall("glClear", frame, false, policy);
    require(static_cast<bool>(status), "non-pointer legacy calls must remain unaffected");

    std::cout << "Win32 OpenGL guest policy contracts passed\n";
    return 0;
}
