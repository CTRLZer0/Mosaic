/*
 * Mosaic — bounded ARM32 AOT graph discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <AOT32GraphBuilder.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <string>
#include <unordered_set>

#include <AOT32BlockDecoder.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

uint64_t packedKey(AOT32BlockKey key) {
    return (static_cast<uint64_t>(key.guestPC) << 1U) |
           (key.mode == AOT32BlockMode::Thumb ? 1U : 0U);
}

core::Status validateKey(AOT32BlockKey key) {
    if (key.mode != AOT32BlockMode::Arm && key.mode != AOT32BlockMode::Thumb) {
        return invalid("AOT32 graph contains an invalid instruction mode");
    }
    const uint32_t alignment = key.mode == AOT32BlockMode::Thumb ? 2U : 4U;
    if ((key.guestPC & (alignment - 1U)) != 0) {
        return invalid("AOT32 graph target is not aligned for its instruction mode");
    }
    return core::Status::ok();
}

core::Status targetMode(AOT32TargetMode target, AOT32BlockMode& mode) {
    switch (target) {
        case AOT32TargetMode::Arm:
            mode = AOT32BlockMode::Arm;
            return core::Status::ok();
        case AOT32TargetMode::Thumb:
            mode = AOT32BlockMode::Thumb;
            return core::Status::ok();
        case AOT32TargetMode::FromAddressBit0:
            return unsupported("static AOT32 target unexpectedly depends on address bit 0");
    }
    return invalid("AOT32 target has an invalid instruction mode");
}

core::Status executableWindow(const GuestAddressSpace& memory,
                              uint32_t guestPC,
                              size_t maximumBytes,
                              GuestAddressSpace::ReadLease& lease) {
    const auto regions = memory.regions();
    for (const auto& region : regions) {
        if (!hasAccess(region.access, MemoryAccess::Read | MemoryAccess::Execute)) continue;
        const uint64_t begin = region.address;
        const uint64_t end = begin + region.size;
        if (guestPC < begin || static_cast<uint64_t>(guestPC) >= end) continue;

        const uint64_t remaining = end - guestPC;
        const uint64_t bounded = std::min<uint64_t>(remaining, maximumBytes);
        if (bounded == 0 || bounded > std::numeric_limits<size_t>::max()) {
            return invalid("AOT32 executable window has an invalid size");
        }
        return memory.pinRead(guestPC, static_cast<size_t>(bounded), lease);
    }
    return invalid("AOT32 block entry is not inside readable executable guest memory");
}

core::Status contextualize(core::Status status, uint32_t guestPC, const char* stage) {
    if (status) return status;
    std::string message = stage;
    message += " at guest PC 0x";
    constexpr char digits[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) {
        message.push_back(digits[(guestPC >> shift) & 0xFU]);
    }
    message += ": ";
    message += status.message;
    return core::Status::error(status.code, message);
}

}  // namespace

core::Status AOT32GraphBuilder::build(const GuestAddressSpace& memory,
                                       AOT32BlockKey entry,
                                       const AOT32GraphBuildConfig& config,
                                       const AOT32RegisterMap& registers,
                                       AOT32CompiledGraph& out) {
    out = {};
    out.entry = entry;

    auto status = validateKey(entry);
    if (!status) return status;
    if (config.maximumBlocks == 0 || config.maximumInstructionsPerBlock == 0 ||
        config.maximumBytesPerBlock < 4) {
        return invalid("AOT32 graph limits are invalid");
    }
    if (!(status = registers.validate())) return status;

    std::deque<AOT32BlockKey> pending;
    std::unordered_set<uint64_t> scheduled;

    auto schedule = [&](AOT32BlockKey key) -> core::Status {
        auto keyStatus = validateKey(key);
        if (!keyStatus) return keyStatus;
        const uint64_t packed = packedKey(key);
        if (scheduled.contains(packed)) return core::Status::ok();
        if (scheduled.size() >= config.maximumBlocks) {
            return unsupported("AOT32 graph exceeds configured block limit");
        }
        scheduled.insert(packed);
        pending.push_back(key);
        return core::Status::ok();
    };

    if (!(status = schedule(entry))) return status;
    for (const auto& seed : config.staticSeeds) {
        if (!(status = schedule(seed))) {
            return contextualize(status, seed.guestPC, "AOT32 static-seed scheduling failed");
        }
    }

    while (!pending.empty()) {
        const AOT32BlockKey key = pending.front();
        pending.pop_front();

        GuestAddressSpace::ReadLease lease;
        status = executableWindow(memory, key.guestPC, config.maximumBytesPerBlock, lease);
        if (!status) return contextualize(status, key.guestPC, "AOT32 executable-window lookup failed");

        AOT32CompiledBlock compiled;
        compiled.key = key;
        status = AOT32BlockDecoder::decode(lease.bytes(), key.guestPC, key.mode,
                                            config.maximumInstructionsPerBlock, compiled.ir);
        if (!status) return contextualize(status, key.guestPC, "AOT32 block decode failed");

        status = AOT32AArch64Emitter::emit(compiled.ir, registers, compiled.emitted);
        if (!status) return contextualize(status, key.guestPC, "AOT32 AArch64 emission failed");
        if (!compiled.emitted.hasTerminal) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT32 emitted block lost its terminal boundary");
        }

        const auto& terminal = compiled.emitted.terminal;
        switch (terminal.op) {
            case AOT32IROp::BranchZero:
            case AOT32IROp::BranchNonZero: {
                AOT32BlockMode mode = AOT32BlockMode::Arm;
                if (!(status = targetMode(terminal.targetMode, mode))) return status;
                if (!(status = schedule({terminal.targetPC, mode}))) return status;
                if (!(status = schedule({terminal.fallthroughPC, key.mode}))) return status;
                break;
            }
            case AOT32IROp::BranchDirect: {
                AOT32BlockMode mode = AOT32BlockMode::Arm;
                if (!(status = targetMode(terminal.targetMode, mode))) return status;
                if (!(status = schedule({terminal.targetPC, mode}))) return status;
                if (terminal.condition != AOT32Condition::Always) {
                    if (!(status = schedule({terminal.fallthroughPC, key.mode}))) return status;
                }
                break;
            }
            case AOT32IROp::CallDirect: {
                AOT32BlockMode mode = AOT32BlockMode::Arm;
                if (!(status = targetMode(terminal.targetMode, mode))) return status;
                if (!(status = schedule({terminal.targetPC, mode}))) return status;
                if (!(status = schedule({terminal.fallthroughPC, key.mode}))) return status;
                break;
            }
            case AOT32IROp::CallRegister:
            case AOT32IROp::SupervisorCall:
                if (!(status = schedule({terminal.fallthroughPC, key.mode}))) return status;
                break;
            case AOT32IROp::BranchRegister:
            case AOT32IROp::LoadPCWord:
                if (terminal.condition != AOT32Condition::Always) {
                    if (!(status = schedule({terminal.fallthroughPC, key.mode}))) return status;
                }
                break;
            case AOT32IROp::PopRegisters:
                if ((terminal.registerMask() & (1U << 15U)) == 0) {
                    return core::Status::error(core::StatusCode::IntegrityFailure,
                                               "non-terminal POP reached AOT32 graph boundary");
                }
                // The popped PC is dynamic and selects ARM/Thumb from bit 0.
                // A conditional POP-PC still has a static false-path successor.
                if (terminal.condition != AOT32Condition::Always) {
                    if (!(status = schedule({terminal.fallthroughPC, key.mode}))) return status;
                }
                break;
            default:
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "AOT32 emitted terminal is not control flow");
        }

        out.blocks.push_back(std::move(compiled));
    }

    std::sort(out.blocks.begin(), out.blocks.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.key.guestPC != rhs.key.guestPC) return lhs.key.guestPC < rhs.key.guestPC;
        return static_cast<uint8_t>(lhs.key.mode) < static_cast<uint8_t>(rhs.key.mode);
    });

    return core::Status::ok();
}

}  // namespace mosaic::legacy32
