/*
 * Mosaic — AArch64 AOT32 encoder contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AArch64Encoder.h>

#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

int main() {
    uint32_t word = 0;

    assert(AArch64Encoder::nop() == 0xD503201FU);
    assert(AArch64Encoder::reverseBytes32(5U, 6U, word));
    assert(word == 0x5AC008C5U);
    assert(AArch64Encoder::reverseBytesHalfwords32(7U, 8U, word));
    assert(word == 0x5AC00507U);

    assert(AArch64Encoder::fmovSingleFromW(2U, 5U, word));
    assert(word == 0x1E2700A2U);
    assert(AArch64Encoder::convertDoubleFromSingle(2U, 3U, word));
    assert(word == 0x1E22C062U);
    assert(AArch64Encoder::fmovXFromDouble(7U, 3U, word));
    assert(word == 0x9E660067U);
    assert(AArch64Encoder::fmovDoubleFromX(4U, 9U, word));
    assert(word == 0x9E670124U);
    assert(AArch64Encoder::multiplyDouble(5U, 6U, 7U, word));
    assert(word == 0x1E6708C5U);
    assert(AArch64Encoder::convertSigned32FromDouble(8U, 9U, word));
    assert(word == 0x1E780128U);

    assert(AArch64Encoder::branch(4, word));
    assert(word == 0x14000001U);
    assert(AArch64Encoder::branch(-4, word));
    assert(word == 0x17FFFFFFU);
    assert(AArch64Encoder::branchLink(8, word));
    assert(word == 0x94000002U);

    assert(AArch64Encoder::branchConditional(8, AOT32Condition::Equal, word));
    assert(word == 0x54000040U);
    assert(AArch64Encoder::branchConditional(-4, AOT32Condition::NotEqual, word));
    assert(word == 0x54FFFFE1U);

    assert(AArch64Encoder::compareBranchZero32(7, 8, false, word));
    assert(word == 0x34000047U); // CBZ w7,+8
    assert(AArch64Encoder::compareBranchZero32(7, 8, true, word));
    assert(word == 0x35000047U); // CBNZ w7,+8

    assert(AArch64Encoder::addImmediate32(1, 2, 5, false, word));
    assert(word == 0x11001441U);
    assert(AArch64Encoder::addImmediate32(1, 2, 5, true, word));
    assert(word == 0x31001441U);
    assert(AArch64Encoder::subImmediate32(3, 4, 7, false, word));
    assert(word == 0x51001C83U);
    assert(AArch64Encoder::subImmediate32(31, 2, 5, true, word));
    assert(word == 0x7100145FU);

    // Host SP frame management for callee-saved x19-x24.
    assert(AArch64Encoder::subImmediate64(31, 31, 48, false, word));
    assert(word == 0xD100C3FFU);
    assert(AArch64Encoder::addImmediate64(31, 31, 48, false, word));
    assert(word == 0x9100C3FFU);

    assert(AArch64Encoder::addRegister32(0, 1, 2, false, word));
    assert(word == 0x0B020020U);
    assert(AArch64Encoder::addRegister32(0, 1, 2, true, word));
    assert(word == 0x2B020020U);
    assert(AArch64Encoder::subRegister32(0, 1, 2, false, word));
    assert(word == 0x4B020020U);
    assert(AArch64Encoder::subRegister32(0, 1, 2, true, word));
    assert(word == 0x6B020020U);
    assert(AArch64Encoder::addRegister64(24, 23, 24, word));
    assert(word == 0x8B1802F8U);
    assert(AArch64Encoder::andRegister32(0, 1, 2, word));
    assert(word == 0x0A020020U);
    assert(AArch64Encoder::orrRegister32(0, 1, 2, word));
    assert(word == 0x2A020020U);
    assert(AArch64Encoder::orrRegister64(23, 31, 3, word));
    assert(word == 0xAA0303F7U);

    assert(AArch64Encoder::movz32(3, 0x1234U, 0, word));
    assert(word == 0x52824683U);
    assert(AArch64Encoder::movz32(3, 0x1234U, 16, word));
    assert(word == 0x52A24683U);
    assert(AArch64Encoder::movk32(3, 0x5678U, 0, word));
    assert(word == 0x728ACF03U);

    assert(AArch64Encoder::loadUnsignedImmediate8(3, 24, 5, word));
    assert(word == 0x39401703U);
    assert(AArch64Encoder::storeUnsignedImmediate8(3, 24, 5, word));
    assert(word == 0x39001703U);
    assert(AArch64Encoder::loadUnsignedImmediate16(3, 24, 6, word));
    assert(word == 0x79400F03U);
    assert(AArch64Encoder::storeUnsignedImmediate16(3, 24, 6, word));
    assert(word == 0x79000F03U);
    assert(AArch64Encoder::loadUnsignedImmediate32(3, 0, 16, word));
    assert(word == 0xB9401003U);
    assert(AArch64Encoder::storeUnsignedImmediate32(20, 0, 56, word));
    assert(word == 0xB9003814U);

    assert(AArch64Encoder::storeUnsignedImmediate64(19, 31, 0, word));
    assert(word == 0xF90003F3U);
    assert(AArch64Encoder::storeUnsignedImmediate64(20, 31, 8, word));
    assert(word == 0xF90007F4U);
    assert(AArch64Encoder::storeUnsignedImmediate64(24, 31, 40, word));
    assert(word == 0xF90017F8U);
    assert(AArch64Encoder::loadUnsignedImmediate64(19, 31, 0, word));
    assert(word == 0xF94003F3U);
    assert(AArch64Encoder::loadUnsignedImmediate64(20, 31, 8, word));
    assert(word == 0xF94007F4U);
    assert(AArch64Encoder::loadUnsignedImmediate64(24, 31, 40, word));
    assert(word == 0xF94017F8U);

    assert(AArch64Encoder::branchRegister(5, word));
    assert(word == 0xD61F00A0U);
    assert(AArch64Encoder::branchLinkRegister(5, word));
    assert(word == 0xD63F00A0U);
    assert(AArch64Encoder::returnRegister(30, word));
    assert(word == 0xD65F03C0U);

    assert(AArch64Encoder::readNZCV(3, word));
    assert(word == 0xD53B4203U);
    assert(AArch64Encoder::writeNZCV(3, word));
    assert(word == 0xD51B4203U);

    // Fail closed rather than silently truncate or rescale invalid fields.
    assert(!AArch64Encoder::branch(2, word));
    assert(!AArch64Encoder::branch(int64_t{1} << 27, word));
    assert(!AArch64Encoder::branchConditional(int64_t{1} << 20,
                                               AOT32Condition::Equal, word));
    assert(!AArch64Encoder::branchConditional(4, AOT32Condition::Always, word));
    assert(!AArch64Encoder::compareBranchZero32(32, 4, false, word));
    assert(!AArch64Encoder::compareBranchZero32(0, 2, false, word));
    assert(!AArch64Encoder::addImmediate32(0, 1, 4096, false, word));
    assert(!AArch64Encoder::addImmediate64(0, 1, 4096, false, word));
    assert(!AArch64Encoder::movz32(0, 1, 8, word));
    assert(!AArch64Encoder::loadUnsignedImmediate16(0, 1, 3, word));
    assert(!AArch64Encoder::loadUnsignedImmediate32(0, 1, 2, word));
    assert(!AArch64Encoder::storeUnsignedImmediate32(0, 1, 0x4000U, word));
    assert(!AArch64Encoder::loadUnsignedImmediate64(0, 1, 4, word));
    assert(!AArch64Encoder::branchRegister(32, word));
    assert(!AArch64Encoder::andRegister32(32, 0, 1, word));

    return 0;
}
