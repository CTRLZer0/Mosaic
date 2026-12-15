/*
 * Mosaic — Dynarmic-backed AArch64 guest-call executor for x86-64 hosts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/PointerAuthentication.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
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
    const auto found = std::find_if(regions.begin(), regions.end(), [&](const auto& region) {
        return rangeContains(region, address, size, required);
    });
    return found == regions.end() ? nullptr : &*found;
}

[[maybe_unused]] uint8_t* hostAddress(const AArch64GuestMemoryRegion& region,
                                      uint64_t address) {
    return region.hostBase + static_cast<size_t>(address - region.guestBase);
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

    void attach(Dynarmic::A64::Jit* jit) noexcept { jit_ = jit; }
    bool returned() const noexcept { return returned_; }
    const std::string& fault() const noexcept { return fault_; }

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
        for (size_t index = 0; index < regions.size(); ++index) {
            const auto& region = regions[index];
            bool alreadyMapped = false;
            for (const auto& existing : regions_) {
                if (identical(region, existing)) {
                    alreadyMapped = true;
                    break;
                }
            }
            if (!alreadyMapped) regions_.push_back(region);
        }
        return core::Status::ok();
    }

public:
    std::optional<uint32_t> MemoryReadCode(uint64_t address) override {
        const auto* region = findRegion(regions_, address, sizeof(uint32_t),
                                        GuestMemoryAccess::Execute);
        if (region == nullptr || !hasAccess(region->access, GuestMemoryAccess::Read)) {
            fail("execute from unmapped/non-executable guest address", address);
            return std::nullopt;
        }
        const auto* backing = hostAddress(*region, address);
        if (!hostBackingAccessible(backing, sizeof(uint32_t), false)) {
            fail("execute from inaccessible host backing", address);
            return std::nullopt;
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

    void ExceptionRaised(uint64_t pc, Dynarmic::A64::Exception) override {
        fail("AArch64 guest exception at PC", pc);
    }
    void AddTicks(uint64_t) override {}
    uint64_t GetTicksRemaining() override { return std::numeric_limits<uint64_t>::max(); }
    uint64_t GetCNTPCT() override { return 0; }

private:
    template<typename T>
    T read(uint64_t address) {
        const auto* region = findRegion(regions_, address, sizeof(T), GuestMemoryAccess::Read);
        if (region == nullptr) {
            fail("read from unmapped guest address", address);
            return {};
        }
        const auto* backing = hostAddress(*region, address);
        if (!hostBackingAccessible(backing, sizeof(T), false)) {
            fail("read from inaccessible host backing guest address", address);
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
            fail("write to unmapped/read-only guest address", address);
            return;
        }
        auto* backing = hostAddress(*region, address);
        if (!hostBackingAccessible(backing, sizeof(T), true)) {
            fail("write to inaccessible host backing guest address", address);
            return;
        }
        std::memcpy(backing, &value, sizeof(value));
    }
    void fail(std::string message, uint64_t address) {
        if (!fault_.empty()) return;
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
    std::string fault_;
};

class DynarmicAArch64GuestExecutor final : public AArch64GuestExecutor {
public:
    core::Status invoke(const AArch64GuestCall& call,
                        const std::vector<AArch64GuestMemoryRegion>& memory,
                        AArch64GuestCallResult& out) override;
private:
    alignas(uint32_t) std::array<uint32_t, 1> returnTrampoline_{kReturnInstruction};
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

    std::vector<AArch64GuestMemoryRegion> regions = memory;
    const uint64_t returnAddress = reinterpret_cast<uint64_t>(returnTrampoline_.data());
    regions.push_back({returnAddress,
                       reinterpret_cast<uint8_t*>(returnTrampoline_.data()),
                       sizeof(returnTrampoline_),
                       GuestMemoryAccess::Read | GuestMemoryAccess::Execute});
    DynarmicCallbacks callbacks(regions, call.serviceDispatcher, returnAddress);
    Dynarmic::A64::UserConfig config{.callbacks = &callbacks};
    config.enable_cycle_counting = false;
    config.check_halt_on_memory_access = true;
    config.code_cache_size = 32U * 1024U * 1024U;

    Dynarmic::A64::Jit cpu(config);
    callbacks.attach(&cpu);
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

    if (!callbacks.fault().empty()) {
        return core::Status::error(core::StatusCode::Unsupported, callbacks.fault());
    }
    if (!callbacks.returned()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Dynarmic guest call halted without returning");
    }
    out.x0 = cpu.GetRegister(0);
    out.v0 = cpu.GetVector(0);
    return core::Status::ok();
}
#endif

}  // namespace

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
