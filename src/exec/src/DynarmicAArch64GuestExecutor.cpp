/*
 * Mosaic — Dynarmic-backed AArch64 guest-call executor for x86-64 hosts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/PointerAuthentication.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#ifndef MOSAIC_ENABLE_ARM64_DBT
#define MOSAIC_ENABLE_ARM64_DBT 0
#endif

#if MOSAIC_ENABLE_ARM64_DBT
#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>
#endif

namespace mosaic::exec {
namespace {

[[maybe_unused]] core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}
bool rangeContains(const AArch64GuestMemoryRegion& region, uint64_t address,
                   size_t size, GuestMemoryAccess required) {
    if (region.hostBase == nullptr || region.size == 0 || size == 0 ||
        !hasAccess(region.access, required) || address < region.guestBase) {
        return false;
    }
    const uint64_t offset = address - region.guestBase;
    return offset <= region.size && size <= region.size - static_cast<size_t>(offset);
}

[[maybe_unused]] const AArch64GuestMemoryRegion* findRegion(
    const std::vector<AArch64GuestMemoryRegion>& regions, uint64_t address,
    size_t size, GuestMemoryAccess required) {
    // Callers keep `regions` sorted by guestBase (see sortRegions()).
    const auto next = std::upper_bound(
        regions.begin(), regions.end(), address,
        [](uint64_t value, const AArch64GuestMemoryRegion& region) {
            return value < region.guestBase;
        });
    if (next == regions.begin()) return nullptr;
    const auto& candidate = *(next - 1);
    return rangeContains(candidate, address, size, required)
        ? &candidate : nullptr;
}

[[maybe_unused]] uint8_t* hostAddress(const AArch64GuestMemoryRegion& region,
                                      uint64_t address) {
    return region.hostBase + static_cast<size_t>(address - region.guestBase);
}

// Sorted, merged [start, end) intervals. Host objects are registered as
// individual ranges when allocated; keeping a linear vector made every
// registration and lookup O(number of host objects), which dominated startup.
using HostRangeMap = std::map<uint64_t, uint64_t>;
std::mutex gHostReadableRangeMutex;
HostRangeMap gHostReadableRanges;
std::mutex gHostWritableRangeMutex;
HostRangeMap gHostWritableRanges;
bool rangeListContainsLocked(const HostRangeMap& ranges, uint64_t address,
                             size_t size) {
    if (address > (std::numeric_limits<uint64_t>::max)() - size) return false;
    const uint64_t end = address + size;
    const auto next = ranges.upper_bound(address);
    if (next == ranges.begin()) return false;
    return std::prev(next)->second >= end;
}
void registerHostRangeLocked(HostRangeMap& ranges, uint64_t address,
                             size_t size) {
    uint64_t start = address;
    uint64_t end = address + size;
    auto it = ranges.lower_bound(start);
    if (it != ranges.begin()) {
        const auto previous = std::prev(it);
        if (previous->second >= start) {
            start = previous->first;
            end = (std::max)(end, previous->second);
            it = ranges.erase(previous);
        }
    }
    while (it != ranges.end() && it->first <= end) {
        end = (std::max)(end, it->second);
        it = ranges.erase(it);
    }
    ranges.emplace(start, end);
}

struct GuestThreadLocalBlock {
    alignas(16) std::array<uint8_t, 0x1000> bytes{};
    bool registered = false;
};
thread_local GuestThreadLocalBlock gGuestThreadLocalBlock;

uint64_t guestThreadLocalBase() {
    auto& block = gGuestThreadLocalBlock;
    if (!block.registered) {
        const uint64_t address = reinterpret_cast<uint64_t>(block.bytes.data());
        const size_t size = block.bytes.size();
        registerHostReadableRange(address, size);
        registerHostWritableRange(address, size);
        block.registered = true;
    }
    return reinterpret_cast<uint64_t>(block.bytes.data());
}

bool copyFromHostReadableRange(uint64_t address, void* destination, size_t size) {
    if (address == 0 || destination == nullptr || size == 0 ||
        address > (std::numeric_limits<uint64_t>::max)() - size) {
        return false;
    }
    std::lock_guard lock(gHostReadableRangeMutex);
    if (!rangeListContainsLocked(gHostReadableRanges, address, size)) return false;
    std::memcpy(destination, reinterpret_cast<const void*>(address), size);
    return true;
}

bool copyToHostWritableRange(uint64_t address, const void* source, size_t size) {
    if (address == 0 || source == nullptr || size == 0 ||
        address > (std::numeric_limits<uint64_t>::max)() - size) {
        return false;
    }
    std::lock_guard lock(gHostWritableRangeMutex);
    if (!rangeListContainsLocked(gHostWritableRanges, address, size)) return false;
    std::memcpy(reinterpret_cast<void*>(address), source, size);
    return true;
}

[[maybe_unused]] bool hostBackingAccessible(const uint8_t* address, size_t size,
                                            bool write) {
    if (address == nullptr || size == 0) return false;
#if defined(_WIN32)
    const uintptr_t start = reinterpret_cast<uintptr_t>(address);
    if (start > (std::numeric_limits<uintptr_t>::max)() - size) return false;
    const uintptr_t end = start + size;
    uintptr_t cursor = start;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &info, sizeof(info)) == 0 ||
            info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
        const bool writable = info.Protect == PAGE_READWRITE || info.Protect == PAGE_WRITECOPY ||
                              info.Protect == PAGE_EXECUTE_READWRITE || info.Protect == PAGE_EXECUTE_WRITECOPY;
        if (write && !writable) return false;
        const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        if (regionEnd <= cursor) return false;
        cursor = (std::min)(end, regionEnd);
    }
#else
    (void)write;
#endif
    return true;
}

#if MOSAIC_ENABLE_ARM64_DBT
constexpr uint32_t kReturnSVC = 0x4D53;
constexpr uint32_t kReturnInstruction = 0xD4000001U | (kReturnSVC << 5U);
std::mutex gFallbackAtomicMutex;
class DynarmicCallbacks final : public Dynarmic::A64::UserCallbacks,
                               public AArch64GuestMemoryMapper {
public:
    DynarmicCallbacks(std::vector<AArch64GuestMemoryRegion>& regions,
                      AArch64GuestServiceDispatcher* dispatcher,
                      uint64_t invocationReturnAddress)
        : regions_(regions), dispatcher_(dispatcher),
          invocationReturnAddress_(invocationReturnAddress) {}

    void prepare(AArch64GuestServiceDispatcher* dispatcher,
                 uint64_t invocationReturnAddress) noexcept {
        dispatcher_ = dispatcher;
        invocationReturnAddress_ = invocationReturnAddress;
        returned_ = false;
        fault_.clear();
        jit_ = nullptr;
    }

    void attach(Dynarmic::A64::Jit* jit) noexcept { jit_ = jit; }
    bool returned() const noexcept { return returned_; }
    const std::string& fault() const noexcept { return fault_; }

    void sortRegions() {
        std::sort(regions_.begin(), regions_.end(),
                  [](const AArch64GuestMemoryRegion& left,
                     const AArch64GuestMemoryRegion& right) {
                      return left.guestBase < right.guestBase;
                  });
        regionsDisjoint_ = true;
        for (size_t index = 1; index < regions_.size(); ++index) {
            const auto& previous = regions_[index - 1];
            const auto& current = regions_[index];
            if (previous.size != 0 &&
                current.guestBase - previous.guestBase < previous.size) {
                regionsDisjoint_ = false;
                break;
            }
        }
        // Validating host backing with VirtualQuery on every guest load/store
        // is prohibitively expensive (several hundred regions, millions of
        // accesses). Region sets are stable across calls, so validate them
        // once per distinct layout and remember whether all backings are
        // accessible. Unusual/inaccessible mappings fall back to the
        // per-access checks.
        uint64_t fingerprint = 1469598103934665603ULL;
        const auto mix = [&fingerprint](uint64_t value) {
            fingerprint ^= value;
            fingerprint *= 1099511628211ULL;
        };
        for (const auto& region : regions_) {
            mix(region.guestBase);
            mix(reinterpret_cast<uint64_t>(region.hostBase));
            mix(region.size);
            mix(static_cast<uint64_t>(region.access));
        }
        if (!regionsDisjoint_ && std::getenv("MOSAIC_TRACE_MEM") != nullptr) {
            static bool reportedOverlap = false;
            if (!reportedOverlap) {
                reportedOverlap = true;
                for (size_t index = 1; index < regions_.size(); ++index) {
                    const auto& previous = regions_[index - 1];
                    const auto& current = regions_[index];
                    if (previous.size != 0 &&
                        current.guestBase - previous.guestBase < previous.size) {
                        std::fprintf(stderr,
                                     "[MosaicMemMap] overlap prev=0x%llx+0x%zx host=%p next=0x%llx+0x%zx host=%p\n",
                                     static_cast<unsigned long long>(previous.guestBase),
                                     previous.size, static_cast<void*>(previous.hostBase),
                                     static_cast<unsigned long long>(current.guestBase),
                                     current.size, static_cast<void*>(current.hostBase));
                        break;
                    }
                }
                std::fflush(stderr);
            }
        }
        if (fingerprint != validatedRegionFingerprint_) {
            bool allValid = true;
            for (const auto& region : regions_) {
                if (region.hostBase == nullptr || region.size == 0) continue;
                const bool needsWrite =
                    hasAccess(region.access, GuestMemoryAccess::Write);
                if (!hostBackingAccessible(region.hostBase, region.size,
                                           false) ||
                    (needsWrite &&
                     !hostBackingAccessible(region.hostBase, region.size,
                                            true))) {
                    allValid = false;
                    break;
                }
            }
            allRegionBackingsValid_ = allValid;
            validatedRegionFingerprint_ = fingerprint;
        }
    }
    bool hostBackingUsable(const uint8_t* backing, size_t size,
                           bool write) const {
        return allRegionBackingsValid_ ||
               hostBackingAccessible(backing, size, write);
    }

    core::Status mapRegions(std::span<const AArch64GuestMemoryRegion> regions) override {
        return publishRegions(regions, false);
    }

    core::Status ensureRegions(std::span<const AArch64GuestMemoryRegion> regions) override {
        return publishRegions(regions, true);
    }

private:
    core::Status publishRegions(std::span<const AArch64GuestMemoryRegion> regions,
                                bool allowIdenticalExisting) {
        if (regions.empty()) return core::Status::ok();
        const auto validRange = [](const AArch64GuestMemoryRegion& region) {
            return region.hostBase != nullptr && region.size != 0 &&
                   region.guestBase <= std::numeric_limits<uint64_t>::max() - region.size;
        };
        const auto overlaps = [](const AArch64GuestMemoryRegion& left,
                                 const AArch64GuestMemoryRegion& right) {
            const uint64_t leftEnd = left.guestBase + left.size;
            const uint64_t rightEnd = right.guestBase + right.size;
            return left.guestBase < rightEnd && right.guestBase < leftEnd;
        };
        const auto identical = [](const AArch64GuestMemoryRegion& left,
                                  const AArch64GuestMemoryRegion& right) {
            return left.guestBase == right.guestBase && left.hostBase == right.hostBase &&
                   left.size == right.size && left.access == right.access;
        };

        size_t missing = 0;
        for (size_t index = 0; index < regions.size(); ++index) {
            const auto& region = regions[index];
            if (!validRange(region)) return invalid("dynamic guest mapping is empty or overflows");
            bool alreadyMapped = false;
            for (const auto& existing : regions_) {
                if (!validRange(existing) || !overlaps(region, existing)) continue;
                if (allowIdenticalExisting && identical(region, existing)) {
                    alreadyMapped = true;
                    continue;
                }
                return invalid("dynamic guest mapping overlaps an existing region");
            }
            for (size_t prior = 0; prior < index; ++prior) {
                if (!overlaps(region, regions[prior])) continue;
                if (allowIdenticalExisting && identical(region, regions[prior])) {
                    alreadyMapped = true;
                    continue;
                }
                return invalid("dynamic guest mapping batch overlaps itself");
            }
            if (!alreadyMapped) ++missing;
        }
        if (missing > regions_.max_size() - regions_.size()) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "dynamic guest mapping count exceeds host limits");
        }
        try {
            regions_.reserve(regions_.size() + missing);
        } catch (const std::bad_alloc&) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "unable to reserve dynamic guest mappings");
        } catch (const std::length_error&) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "dynamic guest mapping count exceeds host limits");
        }
        bool added = false;
        for (size_t index = 0; index < regions.size(); ++index) {
            const auto& region = regions[index];
            bool alreadyMapped = false;
            for (const auto& existing : regions_) {
                if (identical(region, existing)) {
                    alreadyMapped = true;
                    break;
                }
            }
            if (!alreadyMapped) {
                regions_.push_back(region);
                added = true;
            }
        }
        if (added) sortRegions();
        return core::Status::ok();
    }

public:
    std::optional<uint32_t> MemoryReadCode(uint64_t address) override {
        const auto* region = findRegion(regions_, address, sizeof(uint32_t),
                                        GuestMemoryAccess::Execute);
        if (region == nullptr || !hasAccess(region->access, GuestMemoryAccess::Read)) {
            fail("execute from unmapped/non-executable guest address 0x" +
                 hex(address) + guestRegisterContext(), 0);
            return std::nullopt;
        }
        const auto* backing = hostAddress(*region, address);
        if (!hostBackingUsable(backing, sizeof(uint32_t), false)) {
            fail("execute from inaccessible host backing 0x" + hex(address) +
                 guestRegisterContext(), 0);
            return std::nullopt;
        }
        if (std::getenv("MOSAIC_TRACE_MEM") != nullptr) {
            MEMORY_BASIC_INFORMATION info{};
            const SIZE_T queried = VirtualQuery(backing, &info, sizeof(info));
            if (queried == 0 || info.State != MEM_COMMIT ||
                (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
                std::fprintf(stderr,
                             "[MosaicMemCode] addr=0x%llx gbase=0x%llx host=%p size=0x%zx access=0x%x backing=%p q=%llu base=%p rsize=0x%llx state=0x%lx protect=0x%lx type=0x%lx\n",
                             static_cast<unsigned long long>(address),
                             static_cast<unsigned long long>(region->guestBase),
                             const_cast<void*>(static_cast<const void*>(region->hostBase)), region->size,
                             static_cast<unsigned>(region->access),
                             const_cast<void*>(static_cast<const void*>(backing)),
                             static_cast<unsigned long long>(queried),
                             info.BaseAddress, static_cast<unsigned long long>(info.RegionSize),
                             static_cast<unsigned long>(info.State),
                             static_cast<unsigned long>(info.Protect),
                             static_cast<unsigned long>(info.Type));
                std::fflush(stderr);
            }
        }
        uint32_t value = 0;
        std::memcpy(&value, backing, sizeof(value));
        // ARM64e code runs with unsigned pointers on hosts without PAC:
        // Dynarmic only ever sees the equivalent plain instruction.
        if constexpr (usesUnsignedPointerAuthentication())
            value = rewritePointerAuthenticationInstruction(value);
        return value;
    }

    uint8_t MemoryRead8(uint64_t address) override { return read<uint8_t>(address); }
    uint16_t MemoryRead16(uint64_t address) override { return read<uint16_t>(address); }
    uint32_t MemoryRead32(uint64_t address) override { return read<uint32_t>(address); }
    uint64_t MemoryRead64(uint64_t address) override { return read<uint64_t>(address); }
    Dynarmic::A64::Vector MemoryRead128(uint64_t address) override {
        return read<Dynarmic::A64::Vector>(address);
    }

    void MemoryWrite8(uint64_t address, uint8_t value) override { write(address, value); }
    void MemoryWrite16(uint64_t address, uint16_t value) override { write(address, value); }
    void MemoryWrite32(uint64_t address, uint32_t value) override { write(address, value); }
    void MemoryWrite64(uint64_t address, uint64_t value) override { write(address, value); }
    void MemoryWrite128(uint64_t address, Dynarmic::A64::Vector value) override {
        write(address, value);
    }

    void InterpreterFallback(uint64_t pc, size_t numInstructions) override {
        if (jit_ == nullptr || numInstructions == 0) {
            fail("Dynarmic requested an invalid interpreter fallback", pc);
            return;
        }
        auto readWidth = [this](uint64_t address, size_t width) -> uint64_t {
            switch (width) {
                case 1: return MemoryRead8(address);
                case 2: return MemoryRead16(address);
                case 4: return MemoryRead32(address);
                case 8: return MemoryRead64(address);
                default: return 0;
            }
        };
        auto writeWidth = [this](uint64_t address, size_t width, uint64_t value) {
            switch (width) {
                case 1: MemoryWrite8(address, static_cast<uint8_t>(value)); break;
                case 2: MemoryWrite16(address, static_cast<uint16_t>(value)); break;
                case 4: MemoryWrite32(address, static_cast<uint32_t>(value)); break;
                case 8: MemoryWrite64(address, value); break;
            }
        };
        for (size_t index = 0; index < numInstructions; ++index) {
            const uint64_t currentPC = pc + index * sizeof(uint32_t);
            const auto instruction = MemoryReadCode(currentPC);
            if (!instruction.has_value()) return;
            // LDRAA/LDRAB share the LSE atomic encoding group below, so the
            // PAC forms must be recognised first.
            if constexpr (usesUnsignedPointerAuthentication()) {
                FallbackRegisters registers(*this);
                const auto handled = pointerAuthenticationFallback(*instruction, registers);
                if (handled == PointerAuthenticationFallback::Faulted || !fault_.empty()) return;
                if (handled == PointerAuthenticationFallback::Executed) continue;
            }
            const uint32_t opcode = *instruction & 0xfffffc00U;
            size_t width = 0;
            if (opcode == 0x38bfc000U) width = 1;
            else if (opcode == 0x78bfc000U) width = 2;
            else if (opcode == 0xb8bfc000U) width = 4;
            else if (opcode == 0xf8bfc000U) width = 8;
            if (width != 0) {
                const uint32_t rn = (*instruction >> 5U) & 31U;
                const uint32_t rt = *instruction & 31U;
                const uint64_t address = rn == 31U ? jit_->GetSP() : jit_->GetRegister(rn);
                const uint64_t value = readWidth(address, width);
                if (!fault_.empty()) return;
                std::atomic_thread_fence(std::memory_order_acquire);
                if (rt != 31U) jit_->SetRegister(rt, value);
                continue;
            }

            // ARMv8.3-RCpc LDAPUR/STLUR (unscaled immediate) are lowered
            // here because Dynarmic does not translate them. Bit 22 selects
            // load; size selects the width and imm9 is a signed byte offset.
            if ((*instruction & 0x3fa00c00U) == 0x19000000U) {
                width = size_t{1} << ((*instruction >> 30U) & 3U);
                const uint32_t rt = *instruction & 31U;
                const uint32_t rn = (*instruction >> 5U) & 31U;
                uint32_t imm9 = (*instruction >> 12U) & 0x1ffU;
                if ((imm9 & 0x100U) != 0) imm9 |= 0xfffffe00U;
                const uint64_t base = rn == 31U ? jit_->GetSP() : jit_->GetRegister(rn);
                const uint64_t address =
                    base + static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(imm9)));
                const bool load = ((*instruction >> 22U) & 1U) != 0;
                if (load) {
                    const uint64_t value = readWidth(address, width);
                    if (!fault_.empty()) return;
                    std::atomic_thread_fence(std::memory_order_acquire);
                    if (rt != 31U) jit_->SetRegister(rt, value);
                } else {
                    const uint64_t value = rt == 31U ? 0 : jit_->GetRegister(rt);
                    std::atomic_thread_fence(std::memory_order_release);
                    writeWidth(address, width, value);
                    if (!fault_.empty()) return;
                }
                continue;
            }

            // ARMv8.1 LSE compare-and-swap pair (CASP/CASPA/CASPAL/CASPL).
            // The 32-bit and 64-bit widths differ only in the size bit (30);
            // bits 22 and 15 select memory ordering, implemented here as full
            // fences because host threads share no guest cache lines.
            if ((*instruction & 0xbfa07c00U) == 0x08207c00U) {
                const bool is64 = ((*instruction >> 30U) & 1U) != 0;
                const uint32_t rs = (*instruction >> 16U) & 31U;
                const uint32_t rn = (*instruction >> 5U) & 31U;
                const uint32_t rt = *instruction & 31U;
                const size_t width = is64 ? sizeof(uint64_t) : sizeof(uint32_t);
                const uint64_t mask = is64 ? ~uint64_t{0} : 0xffffffffULL;
                const uint64_t address =
                    rn == 31U ? jit_->GetSP() : jit_->GetRegister(rn);
                if (address > (std::numeric_limits<uint64_t>::max)() - width) {
                    fail("CASP guest address overflows", address);
                    return;
                }
                const auto registerValue = [&](uint32_t reg) -> uint64_t {
                    return reg == 31U ? 0 : (jit_->GetRegister(reg) & mask);
                };
                const uint64_t compareLow = registerValue(rs);
                const uint64_t compareHigh = registerValue(rs + 1U);
                const uint64_t desiredLow = registerValue(rt);
                const uint64_t desiredHigh = registerValue(rt + 1U);
                std::lock_guard lock(gFallbackAtomicMutex);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                const uint64_t oldLow = readWidth(address, width) & mask;
                if (!fault_.empty()) return;
                const uint64_t oldHigh = readWidth(address + width, width) & mask;
                if (!fault_.empty()) return;
                if (oldLow == compareLow && oldHigh == compareHigh) {
                    writeWidth(address, width, desiredLow);
                    if (!fault_.empty()) return;
                    writeWidth(address + width, width, desiredHigh);
                    if (!fault_.empty()) return;
                }
                if (rs < 31U) jit_->SetRegister(rs, oldLow);
                if (rs + 1U < 31U) jit_->SetRegister(rs + 1U, oldHigh);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                continue;
            }

            const bool atomicMemoryOp =
                (*instruction & 0x3f200000U) == 0x38200000U;
            const bool compareSwap =
                (*instruction & 0x3fa07c00U) == 0x08a07c00U;
            if (atomicMemoryOp || compareSwap) {
                width = size_t{1} << ((*instruction >> 30U) & 3U);
                const uint32_t rs = (*instruction >> 16U) & 31U;
                const uint32_t rn = (*instruction >> 5U) & 31U;
                const uint32_t rt = *instruction & 31U;
                const uint64_t address = rn == 31U ? jit_->GetSP() : jit_->GetRegister(rn);
                const uint64_t mask = width == 8 ? ~uint64_t{0}
                                                  : ((uint64_t{1} << (width * 8U)) - 1U);
                std::lock_guard lock(gFallbackAtomicMutex);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                const uint64_t oldValue = readWidth(address, width) & mask;
                if (!fault_.empty()) return;
                if (compareSwap) {
                    const uint64_t expected = rs == 31U ? 0 : (jit_->GetRegister(rs) & mask);
                    const uint64_t desired = rt == 31U ? 0 : (jit_->GetRegister(rt) & mask);
                    if (oldValue == expected) writeWidth(address, width, desired);
                    if (rs != 31U) jit_->SetRegister(rs, oldValue);
                } else {
                    const uint32_t operation = (*instruction >> 10U) & 0x3fU;
                    const uint64_t operand = rs == 31U ? 0 : (jit_->GetRegister(rs) & mask);
                    uint64_t newValue = 0;
                    if (operation == 0x00U) newValue = (oldValue + operand) & mask;
                    else if (operation == 0x20U) newValue = operand;
                    else {
                        fail("unsupported ARMv8.1 LSE atomic operation", currentPC);
                        return;
                    }
                    writeWidth(address, width, newValue);
                    if (rt != 31U) jit_->SetRegister(rt, oldValue);
                }
                if (!fault_.empty()) return;
                std::atomic_thread_fence(std::memory_order_seq_cst);
                continue;
            }
            fail("Dynarmic requested an interpreter fallback for unsupported instruction 0x" +
                     hex(*instruction), currentPC);
            return;
        }
        jit_->SetPC(pc + numInstructions * sizeof(uint32_t));
    }
    void CallSVC(uint32_t swi) override {
        if (swi == kReturnSVC) {
            returned_ = true;
            if (jit_ != nullptr) jit_->HaltExecution();
            return;
        }
        if (dispatcher_ != nullptr && jit_ != nullptr) {
            AArch64GuestServiceCallFrame frame;
            for (size_t index = 0; index < frame.generalPurpose.size(); ++index) {
                frame.generalPurpose[index] = jit_->GetRegister(index);
                frame.vectors[index] = jit_->GetVector(index);
            }
            frame.indirectResult = jit_->GetRegister(8);
            for (size_t index = 0; index < frame.scratchGeneralPurpose.size(); ++index) {
                frame.scratchGeneralPurpose[index] = jit_->GetRegister(9 + index);
            }
            for (size_t index = 0; index < frame.calleeSavedGeneralPurpose.size(); ++index) {
                frame.calleeSavedGeneralPurpose[index] = jit_->GetRegister(19 + index);
            }
            for (size_t index = 0; index < frame.calleeSavedVectors.size(); ++index) {
                frame.calleeSavedVectors[index] = jit_->GetVector(8 + index);
            }
            frame.scratch16 = jit_->GetRegister(16);
            frame.linkRegister = jit_->GetRegister(30);
            frame.invocationReturnAddress = invocationReturnAddress_;
            frame.stackPointer = jit_->GetSP();
            frame.memory = std::span<const AArch64GuestMemoryRegion>(
                regions_.data(), regions_.size());
            frame.memoryMapper = this;
            frame.memorySortedDisjoint = regionsDisjoint_;
            const auto status = dispatcher_->dispatch(swi, frame);
            if (!status) {
                fail("guest service dispatch failed: " + status.message, 0);
                return;
            }
            for (size_t index = 0; index < frame.generalPurpose.size(); ++index) {
                jit_->SetRegister(index, frame.generalPurpose[index]);
                jit_->SetVector(index, frame.vectors[index]);
            }
            jit_->SetRegister(8, frame.indirectResult);
            for (size_t index = 0; index < frame.scratchGeneralPurpose.size(); ++index) {
                jit_->SetRegister(9 + index, frame.scratchGeneralPurpose[index]);
            }
            for (size_t index = 0; index < frame.calleeSavedGeneralPurpose.size(); ++index) {
                jit_->SetRegister(19 + index, frame.calleeSavedGeneralPurpose[index]);
            }
            for (size_t index = 0; index < frame.calleeSavedVectors.size(); ++index) {
                jit_->SetVector(8 + index, frame.calleeSavedVectors[index]);
            }
            jit_->SetRegister(16, frame.scratch16);
            jit_->SetRegister(30, frame.linkRegister);
            jit_->SetSP(frame.stackPointer);
            return;
        }
        fail("unsupported guest SVC " + std::to_string(swi), 0);
    }

    /// Register view handed to the shared PAC fallback emulator.
    class FallbackRegisters final : public PointerAuthenticationRegisters {
    public:
        explicit FallbackRegisters(DynarmicCallbacks& owner) : owner_(owner) {}
        uint64_t get(uint32_t index) const override { return owner_.jit_->GetRegister(index); }
        void set(uint32_t index, uint64_t value) override { owner_.jit_->SetRegister(index, value); }
        uint64_t stackPointer() const override { return owner_.jit_->GetSP(); }
        void setStackPointer(uint64_t value) override { owner_.jit_->SetSP(value); }
        std::optional<uint64_t> load64(uint64_t address) override {
            const uint64_t value = owner_.MemoryRead64(address);
            if (!owner_.fault_.empty()) return std::nullopt;
            return value;
        }

    private:
        DynarmicCallbacks& owner_;
    };

    void ExceptionRaised(uint64_t pc, Dynarmic::A64::Exception exception) override {
        fail("AArch64 guest exception (kind=" +
                 std::to_string(static_cast<int>(exception)) + ")" +
                 guestRegisterContext(),
             pc);
    }
    void AddTicks(uint64_t) override {}
    uint64_t GetTicksRemaining() override { return std::numeric_limits<uint64_t>::max(); }
    uint64_t GetCNTPCT() override { return 0; }

private:
    std::string guestRegisterContext() const {
        if (jit_ == nullptr) return {};
        std::string context = " PC=0x" + hex(jit_->GetPC()) +
            " LR=0x" + hex(jit_->GetRegister(30)) +
            " SP=0x" + hex(jit_->GetSP());
        for (uint32_t index = 0; index < 8; ++index) {
            context += " x" + std::to_string(index) + "=0x" +
                hex(jit_->GetRegister(index));
        }
        for (uint32_t index = 19; index <= 28; ++index) {
            context += " x" + std::to_string(index) + "=0x" +
                hex(jit_->GetRegister(index));
        }
        return context;
    }

    template<typename T>
    T read(uint64_t address) {
        const auto* region = findRegion(regions_, address, sizeof(T), GuestMemoryAccess::Read);
        if (region == nullptr) {
            T borrowed{};
            if (copyFromHostReadableRange(address, &borrowed, sizeof(T))) {
                return borrowed;
            }
            fail("read from unmapped guest address 0x" + hex(address) +
                 guestRegisterContext(), 0);
            return {};
        }
        const auto* backing = hostAddress(*region, address);
        if (!hostBackingUsable(backing, sizeof(T), false)) {
            fail("read from inaccessible host backing guest address 0x" + hex(address) +
                 guestRegisterContext(), 0);
            return {};
        }
        T value{};
        std::memcpy(&value, backing, sizeof(value));
        return value;
    }

    template<typename T>
    void write(uint64_t address, const T& value) {
        const auto* region = findRegion(regions_, address, sizeof(T), GuestMemoryAccess::Write);
        if (region == nullptr) {
            if (copyToHostWritableRange(address, &value, sizeof(T))) return;
            uint64_t nearestBase = 0;
            uint64_t nearestSize = 0;
            uint64_t nearestEnd = ~uint64_t{0};
            for (const auto& candidate : regions_) {
                if (candidate.guestBase <= address &&
                    candidate.guestBase >= nearestBase) {
                    nearestBase = candidate.guestBase;
                    nearestSize = candidate.size;
                }
                if (candidate.guestBase > address &&
                    candidate.guestBase < nearestEnd) {
                    nearestEnd = candidate.guestBase;
                }
            }
            char detail[160]{};
            std::snprintf(detail, sizeof(detail),
                          " regions=%zu lower=0x%llx+0x%llx upper=0x%llx",
                          regions_.size(),
                          static_cast<unsigned long long>(nearestBase),
                          static_cast<unsigned long long>(nearestSize),
                          static_cast<unsigned long long>(nearestEnd));
            fail("write to unmapped/read-only guest address 0x" + hex(address) +
                 guestRegisterContext() + detail, 0);
            return;
        }
        auto* backing = hostAddress(*region, address);
        if (!hostBackingUsable(backing, sizeof(T), true)) {
            fail("write to inaccessible host backing guest address 0x" + hex(address) +
                 guestRegisterContext(), 0);
            return;
        }
        std::memcpy(backing, &value, sizeof(value));
    }
    bool tryReadGuestWord(uint64_t address, uint64_t& value) const {
        const auto* region = findRegion(regions_, address, sizeof(uint64_t),
                                        GuestMemoryAccess::Read);
        if (region == nullptr) return false;
        const auto* backing = hostAddress(*region, address);
        if (!hostBackingUsable(backing, sizeof(uint64_t), false)) return false;
        std::memcpy(&value, backing, sizeof(value));
        return true;
    }
    void dumpGuestStackOnFault() const {
        if (jit_ == nullptr) return;
        if (std::getenv("MOSAIC_TRACE_STACK") == nullptr) return;
        const uint64_t sp = jit_->GetSP();
        const uint64_t lr = jit_->GetRegister(30);
        uint64_t fp = jit_->GetRegister(29);
        std::fprintf(stderr,
                     "[MosaicStack] pc=0x%llx lr=0x%llx sp=0x%llx fp=0x%llx\n",
                     static_cast<unsigned long long>(jit_->GetPC()),
                     static_cast<unsigned long long>(lr),
                     static_cast<unsigned long long>(sp),
                     static_cast<unsigned long long>(fp));
        for (unsigned depth = 0; depth < 80 && fp != 0; ++depth) {
            uint64_t next = 0;
            uint64_t savedLr = 0;
            if (!tryReadGuestWord(fp, next) || !tryReadGuestWord(fp + 8, savedLr))
                break;
            std::fprintf(stderr, "[MosaicFrame] #%u fp=0x%llx lr=0x%llx\n",
                         depth,
                         static_cast<unsigned long long>(fp),
                         static_cast<unsigned long long>(savedLr));
            if (next <= fp || (next - fp) > (16U * 1024U * 1024U)) break;
            fp = next;
        }
        for (const auto& region : regions_) {
            if (region.size >= 2U * 1024U * 1024U && sp <= region.guestBase &&
                region.guestBase - sp <= 0x1000U) {
                std::fprintf(stderr,
                             "[MosaicStackBase] base=0x%llx size=0x%zx\n",
                             static_cast<unsigned long long>(region.guestBase),
                             region.size);
                for (unsigned index = 0; index < 16; ++index) {
                    uint64_t word = 0;
                    if (!tryReadGuestWord(region.guestBase + index * 8U, word))
                        break;
                    std::fprintf(stderr, "  +0x%02x: 0x%llx\n", index * 8U,
                                 static_cast<unsigned long long>(word));
                }
                break;
            }
        }
    }
    void fail(std::string message, uint64_t address) {
        if (!fault_.empty()) return;
        dumpGuestStackOnFault();
        if (address != 0) message += " 0x" + hex(address);
        fault_ = std::move(message);
        if (jit_ != nullptr) jit_->HaltExecution();
    }

    static std::string hex(uint64_t value) {
        constexpr char digits[] = "0123456789abcdef";
        std::string result(16, '0');
        for (size_t index = 0; index < result.size(); ++index) {
            result[result.size() - 1 - index] = digits[value & 0xFU];
            value >>= 4U;
        }
        return result;
    }

    std::vector<AArch64GuestMemoryRegion>& regions_;
    AArch64GuestServiceDispatcher* dispatcher_ = nullptr;
    uint64_t invocationReturnAddress_ = 0;
    Dynarmic::A64::Jit* jit_ = nullptr;
    bool returned_ = false;
    bool regionsDisjoint_ = true;
    uint64_t validatedRegionFingerprint_ = 0;
    bool allRegionBackingsValid_ = false;
    std::string fault_;
};

class DynarmicAArch64GuestExecutor final : public AArch64GuestExecutor {
public:
    core::Status invoke(const AArch64GuestCall& call,
                        const std::vector<AArch64GuestMemoryRegion>& memory,
                        AArch64GuestCallResult& out) override;
private:
    struct Frame {
        std::vector<AArch64GuestMemoryRegion> regions;
        DynarmicCallbacks callbacks;
        std::unique_ptr<Dynarmic::A64::Jit> jit;
        uint64_t tpidrEl0 = 0;
        uint64_t tpidrroEl0 = 0;

        Frame() : callbacks(regions, nullptr, 0) {}
    };

    alignas(uint32_t) std::array<uint32_t, 1> returnTrampoline_{kReturnInstruction};
    std::vector<std::unique_ptr<Frame>> frames_;
    size_t activeDepth_ = 0;
};

core::Status DynarmicAArch64GuestExecutor::invoke(
    const AArch64GuestCall& call,
    const std::vector<AArch64GuestMemoryRegion>& memory,
    AArch64GuestCallResult& out) {
    if (call.entryPoint == 0 || (call.entryPoint & 3U) != 0U) {
        return invalid("AArch64 guest entry point is null or misaligned");
    }
    if (call.argumentCount > call.arguments.size()) {
        return invalid("AArch64 guest call has too many register arguments");
    }
    if (call.vectorArgumentCount > call.vectorArguments.size()) {
        return invalid("AArch64 guest call has too many vector arguments");
    }
    if (call.stackPointer != 0 && (call.stackPointer & 0xFU) != 0U) {
        return invalid("AArch64 guest stack pointer is not 16-byte aligned");
    }

    // A guest call can re-enter the same executor (for example a dlopen
    // initializer runs while the caller is still executing on this instance),
    // so each active nesting depth gets its own JIT and callback frame.
    struct DepthGuard {
        size_t& depth;
        ~DepthGuard() { --depth; }
    } depthGuard{activeDepth_};
    const size_t depth = activeDepth_++;
    if (frames_.size() <= depth) {
        frames_.push_back(std::make_unique<Frame>());
    }
    Frame& frame = *frames_[depth];

    const uint64_t returnAddress = reinterpret_cast<uint64_t>(returnTrampoline_.data());
    frame.regions.clear();
    frame.regions.reserve(memory.size() + 256);
    frame.regions.insert(frame.regions.end(), memory.begin(), memory.end());
    frame.regions.push_back({returnAddress,
                             reinterpret_cast<uint8_t*>(returnTrampoline_.data()),
                             sizeof(returnTrampoline_),
                             GuestMemoryAccess::Read | GuestMemoryAccess::Execute});
    frame.callbacks.sortRegions();
    frame.callbacks.prepare(call.serviceDispatcher, returnAddress);
    frame.tpidrEl0 = guestThreadLocalBase();
    frame.tpidrroEl0 = frame.tpidrEl0;
    if (!frame.jit) {
        Dynarmic::A64::UserConfig config{.callbacks = &frame.callbacks};
        config.tpidr_el0 = &frame.tpidrEl0;
        config.tpidrro_el0 = &frame.tpidrroEl0;
        config.enable_cycle_counting = false;
        config.check_halt_on_memory_access = true;
        config.code_cache_size = 32U * 1024U * 1024U;
        frame.jit = std::make_unique<Dynarmic::A64::Jit>(config);
    }

    auto& cpu = *frame.jit;
    frame.callbacks.attach(&cpu);
    for (uint32_t index = 0; index < 31; ++index) {
        cpu.SetRegister(index, 0);
    }
    const AArch64GuestVector zeroVector{};
    for (uint32_t index = 0; index < 32; ++index) {
        cpu.SetVector(index, zeroVector);
    }
    cpu.SetPC(call.entryPoint);
    cpu.SetSP(call.stackPointer);
    for (size_t index = 0; index < call.argumentCount; ++index) {
        cpu.SetRegister(index, call.arguments[index]);
    }
    cpu.SetRegister(8, call.indirectResultAddress);
    for (size_t index = 0; index < call.vectorArgumentCount; ++index) {
        cpu.SetVector(index, call.vectorArguments[index]);
    }
    cpu.SetRegister(30, returnAddress);
    (void)cpu.Run();

    if (!frame.callbacks.fault().empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   frame.callbacks.fault());
    }
    if (!frame.callbacks.returned()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Dynarmic guest call halted without returning");
    }
    out.x0 = cpu.GetRegister(0);
    out.v0 = cpu.GetVector(0);
    return core::Status::ok();
}
#endif

}  // namespace

void registerHostReadableRange(uint64_t address, size_t size) {
    if (address == 0 || size == 0 ||
        address > (std::numeric_limits<uint64_t>::max)() - size) {
        return;
    }
    std::lock_guard lock(gHostReadableRangeMutex);
    registerHostRangeLocked(gHostReadableRanges, address, size);
}

void registerHostWritableRange(uint64_t address, size_t size) {
    if (address == 0 || size == 0 ||
        address > (std::numeric_limits<uint64_t>::max)() - size) {
        return;
    }
    std::lock_guard lock(gHostWritableRangeMutex);
    registerHostRangeLocked(gHostWritableRanges, address, size);
}

bool isHostReadableRange(uint64_t address, size_t size) {
    if (address == 0 || size == 0 ||
        address > (std::numeric_limits<uint64_t>::max)() - size) {
        return false;
    }
    std::lock_guard lock(gHostReadableRangeMutex);
    return rangeListContainsLocked(gHostReadableRanges, address, size);
}

bool isHostWritableRange(uint64_t address, size_t size) {
    if (address == 0 || size == 0 ||
        address > (std::numeric_limits<uint64_t>::max)() - size) {
        return false;
    }
    std::lock_guard lock(gHostWritableRangeMutex);
    return rangeListContainsLocked(gHostWritableRanges, address, size);
}

std::unique_ptr<AArch64GuestExecutor> makeDynarmicAArch64GuestExecutor() {
#if MOSAIC_ENABLE_ARM64_DBT
    return std::make_unique<DynarmicAArch64GuestExecutor>();
#else
    return {};
#endif
}

bool dynarmicAArch64GuestExecutorAvailable() noexcept {
#if MOSAIC_ENABLE_ARM64_DBT
    return true;
#else
    return false;
#endif
}

}  // namespace mosaic::exec
