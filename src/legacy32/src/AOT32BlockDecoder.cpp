/*
 * Mosaic — legacy iOS ARM32 AOT basic-block decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#include <mosaic/legacy32/AOT32BlockDecoder.h>

#include <limits>

#include <mosaic/legacy32/Arm32Decoder.h>

namespace mosaic::legacy32 {
namespace {

uint16_t readLE16(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) |
           static_cast<uint16_t>(static_cast<uint16_t>(bytes[offset + 1U]) << 8U);
}

uint32_t readLE32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(readLE16(bytes, offset)) |
           (static_cast<uint32_t>(readLE16(bytes, offset + 2U)) << 16U);
}

core::Status truncated(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

core::Status AOT32BlockDecoder::decode(std::span<const uint8_t> bytes,
                                        uint32_t guestPC,
                                        AOT32BlockMode mode,
                                        size_t maxInstructions,
                                        AOT32IRBlock& out) {
    out = {};
    out.guestPC = guestPC;
    out.mode = mode;

    if (bytes.empty()) return truncated("AOT32 basic block has no instruction bytes");
    if (maxInstructions == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 basic-block instruction budget is zero");
    }
    if (mode != AOT32BlockMode::Arm && mode != AOT32BlockMode::Thumb) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 basic block has invalid instruction mode");
    }

    const uint32_t alignment = mode == AOT32BlockMode::Thumb ? 2U : 4U;
    if ((guestPC & (alignment - 1U)) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 basic-block PC is not aligned for its mode");
    }

    size_t cursor = 0;
    uint32_t pc = guestPC;
    out.instructions.reserve(maxInstructions);

    for (size_t index = 0; index < maxInstructions; ++index) {
        AOT32IRInstruction instruction;
        core::Status status;
        size_t instructionSize = 0;

        if (mode == AOT32BlockMode::Arm) {
            instructionSize = 4;
            if (bytes.size() - cursor < instructionSize) {
                return truncated("ARM basic block ends in a partial instruction");
            }
            status = Arm32Decoder::decodeArm(pc, readLE32(bytes, cursor), instruction);
        } else {
            instructionSize = 2;
            if (bytes.size() - cursor < instructionSize) {
                return truncated("Thumb basic block ends in a partial halfword");
            }
            const uint16_t first = readLE16(bytes, cursor);
            instructionSize = Arm32Decoder::thumbInstructionSize(first);
            if (bytes.size() - cursor < instructionSize) {
                return truncated("Thumb basic block ends in a partial Thumb-2 instruction");
            }
            status = instructionSize == 2
                         ? Arm32Decoder::decodeThumb16(pc, first, instruction)
                         : Arm32Decoder::decodeThumb32(pc, first,
                                                       readLE16(bytes, cursor + 2U),
                                                       instruction);
        }
        if (!status) return status;
        if (instruction.guestSize != instructionSize) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "ARM32 decoder returned inconsistent instruction size");
        }

        out.instructions.push_back(instruction);
        cursor += instructionSize;
        if (cursor > std::numeric_limits<uint32_t>::max()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 basic-block size exceeds guest address width");
        }
        out.guestSize = static_cast<uint32_t>(cursor);

        if (instruction.terminatesBasicBlock()) return core::Status::ok();

        if (pc > std::numeric_limits<uint32_t>::max() - instructionSize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 basic-block PC overflows guest address space");
        }
        pc += static_cast<uint32_t>(instructionSize);
    }

    return core::Status::error(core::StatusCode::Unsupported,
                               "AOT32 basic block exceeded instruction budget before a boundary");
}

}  // namespace mosaic::legacy32
