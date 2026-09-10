/*
 * Mosaic — Dynarmic-backed AArch64 guest-call executor for x86-64 hosts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/AArch64GuestExecutor.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#ifndef MOSAIC_ENABLE_ARM64_DBT
#define MOSAIC_ENABLE_ARM64_DBT 0
#endif

#if MOSAIC_ENABLE_ARM64_DBT
#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>
#endif

namespace mosaic::exec {
namespace {

core::Status invalid(std::string message) {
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

const AArch64GuestMemoryRegion* findRegion(
    const std::vector<AArch64GuestMemoryRegion>& regions, uint64_t address,
    size_t size, GuestMemoryAccess required) {
    const auto found = std::find_if(regions.begin(), regions.end(), [&](const auto& region) {
        return rangeContains(region, address, size, required);
    });
    return found == regions.end() ? nullptr : &*found;
}

uint8_t* hostAddress(const AArch64GuestMemoryRegion& region, uint64_t address) {
    return region.hostBase + static_cast<size_t>(address - region.guestBase);
}

#if MOSAIC_ENABLE_ARM64_DBT
constexpr uint32_t kReturnSVC = 0x4D53;
constexpr uint32_t kReturnInstruction = 0xD4000001U | (kReturnSVC << 5U);
class DynarmicCallbacks final : public Dynarmic::A64::UserCallbacks,
                               public AArch64GuestMemoryMapper {
public:
    DynarmicCallbacks(std::vector<AArch64GuestMemoryRegion>& regions,
                      AArch64GuestServiceDispatcher* dispatcher)
        : regions_(regions), dispatcher_(dispatcher) {}

    void attach(Dynarmic::A64::Jit* jit) noexcept { jit_ = jit; }
    bool returned() const noexcept { return returned_; }
    const std::string& fault() const noexcept { return fault_; }

    core::Status mapRegion(AArch64GuestMemoryRegion region) override {
        if (region.hostBase == nullptr || region.size == 0 ||
            region.guestBase > std::numeric_limits<uint64_t>::max() - region.size) {
            return invalid("dynamic guest mapping is empty or overflows");
        }
        const uint64_t end = region.guestBase + region.size;
        for (const auto& existing : regions_) {
            if (existing.size == 0 ||
                existing.guestBase > std::numeric_limits<uint64_t>::max() - existing.size) continue;
            const uint64_t existingEnd = existing.guestBase + existing.size;
            if (region.guestBase < existingEnd && existing.guestBase < end) {
                return invalid("dynamic guest mapping overlaps an existing region");
            }
        }
        regions_.push_back(region);
        return core::Status::ok();
    }

    std::optional<uint32_t> MemoryReadCode(uint64_t address) override {
        const auto* region = findRegion(regions_, address, sizeof(uint32_t),
                                        GuestMemoryAccess::Execute);
        if (region == nullptr || !hasAccess(region->access, GuestMemoryAccess::Read)) {
            fail("execute from unmapped/non-executable guest address", address);
            return std::nullopt;
        }
        uint32_t value = 0;
        std::memcpy(&value, hostAddress(*region, address), sizeof(value));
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

    void InterpreterFallback(uint64_t pc, size_t) override {
        fail("Dynarmic requested an interpreter fallback at guest PC", pc);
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
            frame.scratch16 = jit_->GetRegister(16);
            frame.linkRegister = jit_->GetRegister(30);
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
            jit_->SetRegister(16, frame.scratch16);
            jit_->SetRegister(30, frame.linkRegister);
            jit_->SetSP(frame.stackPointer);
            return;
        }
        fail("unsupported guest SVC " + std::to_string(swi), 0);
    }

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
        T value{};
        std::memcpy(&value, hostAddress(*region, address), sizeof(value));
        return value;
    }

    template<typename T>
    void write(uint64_t address, const T& value) {
        const auto* region = findRegion(regions_, address, sizeof(T), GuestMemoryAccess::Write);
        if (region == nullptr) {
            fail("write to unmapped/read-only guest address", address);
            return;
        }
        std::memcpy(hostAddress(*region, address), &value, sizeof(value));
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
    DynarmicCallbacks callbacks(regions, call.serviceDispatcher);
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
