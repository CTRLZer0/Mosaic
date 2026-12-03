/*
 * Mosaic — Dynarmic-backed ARMv7/ARMv7s execution for Legacy32.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Mosaic integration of Dynarmic A32. This implementation uses Dynarmic's
 * public execution API with Mosaic guest memory, Darwin32 services and
 * platform-import contracts; it is not derived from LiveExec32.
 */
#include <DynarmicA32Backend.h>

#include <AOT32MemoryArena.h>
#include <Darwin32Syscall.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <string>

#if defined(MOSAIC_LEGACY32_DYNARMIC)
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <dynarmic/interface/A32/coprocessor.h>
#include <dynarmic/interface/exclusive_monitor.h>
#include <dynarmic/interface/halt_reason.h>
#endif

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

[[maybe_unused]] core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

#if defined(MOSAIC_LEGACY32_DYNARMIC)
constexpr uint32_t kSyntheticPlatformSVC = 0xF1U;
constexpr uint32_t kArmSyntheticPlatformInstruction = 0xEF000000U | kSyntheticPlatformSVC;

class UserCP15 final : public Dynarmic::A32::Coprocessor {
public:
    using CoprocReg = Dynarmic::A32::CoprocReg;
    using Callback = Dynarmic::A32::Coprocessor::Callback;
    using One = Dynarmic::A32::Coprocessor::CallbackOrAccessOneWord;
    using Two = Dynarmic::A32::Coprocessor::CallbackOrAccessTwoWords;

    std::optional<Callback> CompileInternalOperation(bool, unsigned, CoprocReg,
                                                      CoprocReg, CoprocReg,
                                                      unsigned) override {
        return std::nullopt;
    }

    One CompileSendOneWord(bool two, unsigned opc1, CoprocReg crn,
                           CoprocReg crm, unsigned opc2) override {
        if (!two && opc1 == 0 && crn == CoprocReg::C13 &&
            crm == CoprocReg::C0 && opc2 == 2) {
            return &tpidrurw_;
        }
        if (!two && opc1 == 0 && crn == CoprocReg::C7) {
            const bool prefetch = crm == CoprocReg::C5 && opc2 == 4;
            const bool dataBarrier = crm == CoprocReg::C10 &&
                                     (opc2 == 4 || opc2 == 5);
            if (prefetch || dataBarrier) return barrier();
        }
        return std::monostate{};
    }

    Two CompileSendTwoWords(bool, unsigned, CoprocReg) override {
        return std::monostate{};
    }

    One CompileGetOneWord(bool two, unsigned opc1, CoprocReg crn,
                          CoprocReg crm, unsigned opc2) override {
        if (!two && opc1 == 0 && crn == CoprocReg::C13 && crm == CoprocReg::C0) {
            if (opc2 == 2) return &tpidrurw_;
            if (opc2 == 3) return &tpidruro_;
        }
        return std::monostate{};
    }

    Two CompileGetTwoWords(bool, unsigned, CoprocReg) override {
        return std::monostate{};
    }

    std::optional<Callback> CompileLoadWords(bool, bool, CoprocReg,
                                              std::optional<uint8_t>) override {
        return std::nullopt;
    }

    std::optional<Callback> CompileStoreWords(bool, bool, CoprocReg,
                                               std::optional<uint8_t>) override {
        return std::nullopt;
    }

    void loadThreadState(const Arm32State& state) {
        tpidrurw_ = state.tpidrurw;
        tpidruro_ = state.tpidruro;
    }

    void saveThreadState(Arm32State& state) const {
        state.tpidrurw = tpidrurw_;
        state.tpidruro = tpidruro_;
    }

private:
    static Callback barrier() {
        return Callback{
            [](void*, uint32_t, uint32_t) -> uint64_t {
                std::atomic_thread_fence(std::memory_order_seq_cst);
                return 0;
            },
            nullptr};
    }

    uint32_t tpidrurw_ = 0;
    uint32_t tpidruro_ = 0;
};

struct Boundary {
    enum class Kind { None, SVC, Fault } kind = Kind::None;
    uint32_t immediate = 0;
    uint32_t pc = 0;
    std::string diagnostic;
};

class Callbacks final : public Dynarmic::A32::UserCallbacks {
public:
    Callbacks(AOT32MemoryArena& memory, AOT32ExternalRuntime* external,
              uint64_t tickBudget)
        : memory_(memory), external_(external), tickBudget_(tickBudget) {}

    void attach(Dynarmic::A32::Jit& cpu) { cpu_ = &cpu; }
    void clearBoundary() { boundary_ = {}; }
    void resetSliceBudget() { sliceTicks_ = 0; }
    const Boundary& boundary() const { return boundary_; }
    uint64_t ticks() const { return totalTicks_; }
    uint64_t sliceTicks() const { return sliceTicks_; }

    bool IsReadOnlyMemory(uint32_t) override { return false; }

    std::optional<uint32_t> MemoryReadCode(uint32_t address) override {
        if (external_ != nullptr && external_->ownsTarget(address)) {
            return kArmSyntheticPlatformInstruction;
        }
        if (!memory_.validate(address, sizeof(uint32_t), MemoryAccess::Execute)) {
            uint16_t halfword = 0;
            if (memory_.validate(address, sizeof(uint16_t), MemoryAccess::Execute) &&
                readValue(address, halfword, MemoryAccess::Read, false)) {
                return static_cast<uint32_t>(halfword) | 0xBF000000U;
            }
            fault(address, "instruction fetch from non-executable guest memory");
            return std::nullopt;
        }
        uint32_t value = 0;
        if (!readValue(address, value, MemoryAccess::Read, true)) return std::nullopt;
        return value;
    }

    uint8_t MemoryRead8(uint32_t address) override { return read<uint8_t>(address); }
    uint16_t MemoryRead16(uint32_t address) override { return read<uint16_t>(address); }
    uint32_t MemoryRead32(uint32_t address) override {
        const uint32_t value = read<uint32_t>(address);
        if (external_ != nullptr && external_->ownsTarget(value)) {
            if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
                trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
                std::fprintf(stderr, "[legacy32-dbt] load32 %08x -> platform %08x\n",
                             address, value);
            }
        }
        return value;
    }
    uint64_t MemoryRead64(uint32_t address) override { return read<uint64_t>(address); }

    void MemoryWrite8(uint32_t address, uint8_t value) override { write(address, value); }
    void MemoryWrite16(uint32_t address, uint16_t value) override { write(address, value); }
    void MemoryWrite32(uint32_t address, uint32_t value) override { write(address, value); }
    void MemoryWrite64(uint32_t address, uint64_t value) override { write(address, value); }

    bool MemoryWriteExclusive8(uint32_t a, uint8_t v, uint8_t e) override {
        return compareExchange(a, v, e);
    }
    bool MemoryWriteExclusive16(uint32_t a, uint16_t v, uint16_t e) override {
        return compareExchange(a, v, e);
    }
    bool MemoryWriteExclusive32(uint32_t a, uint32_t v, uint32_t e) override {
        return compareExchange(a, v, e);
    }
    bool MemoryWriteExclusive64(uint32_t a, uint64_t v, uint64_t e) override {
        return compareExchange(a, v, e);
    }

    void InterpreterFallback(uint32_t pc, size_t) override {
        fault(pc, "Dynarmic requested an ARM32 interpreter fallback");
    }

    void CallSVC(uint32_t immediate) override {
        boundary_.kind = Boundary::Kind::SVC;
        boundary_.immediate = immediate;
        boundary_.pc = cpu_ != nullptr ? cpu_->Regs()[15] : 0;
        if (cpu_ != nullptr) cpu_->HaltExecution(Dynarmic::HaltReason::UserDefined1);
    }

    void ExceptionRaised(uint32_t pc, Dynarmic::A32::Exception) override {
        fault(pc, "Dynarmic reported an ARM32 guest exception");
    }

    void AddTicks(uint64_t ticks) override {
        const uint64_t totalRoom = std::numeric_limits<uint64_t>::max() - totalTicks_;
        totalTicks_ += std::min(ticks, totalRoom);
        const uint64_t sliceRoom = std::numeric_limits<uint64_t>::max() - sliceTicks_;
        sliceTicks_ += std::min(ticks, sliceRoom);
        if (sliceTicks_ >= tickBudget_ && cpu_ != nullptr) {
            cpu_->HaltExecution(Dynarmic::HaltReason::UserDefined3);
        }
    }

    uint64_t GetTicksRemaining() override {
        return sliceTicks_ >= tickBudget_ ? 0 : tickBudget_ - sliceTicks_;
    }

private:
    template <typename T>
    T read(uint32_t address) {
        T value{};
        readValue(address, value, MemoryAccess::Read, true);
        return value;
    }

    template <typename T>
    bool readValue(uint32_t address, T& value, MemoryAccess access, bool report) {
        auto status = memory_.validate(address, sizeof(T), access);
        if (status) {
            std::array<uint8_t, sizeof(T)> bytes{};
            status = memory_.read(address, bytes);
            if (status) {
                std::memcpy(&value, bytes.data(), sizeof(T));
                return true;
            }
        }
        if (report) fault(address, "invalid ARM32 guest memory read");
        return false;
    }

    template <typename T>
    void write(uint32_t address, T value) {
        std::array<uint8_t, sizeof(T)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        if (!memory_.validate(address, sizeof(T), MemoryAccess::Write) ||
            !memory_.write(address, bytes)) {
            fault(address, "invalid ARM32 guest memory write");
        }
    }

    template <typename T>
    bool compareExchange(uint32_t address, T value, T expected) {
        T current{};
        if (!readValue(address, current, MemoryAccess::Read, true)) return false;
        if (current != expected) return false;
        std::array<uint8_t, sizeof(T)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        if (!memory_.write(address, bytes)) {
            fault(address, "invalid ARM32 exclusive guest memory write");
            return false;
        }
        return true;
    }

    void fault(uint32_t pc, const char* message) {
        if (boundary_.kind == Boundary::Kind::Fault) return;
        boundary_.kind = Boundary::Kind::Fault;
        boundary_.pc = pc;
        boundary_.diagnostic = message;
        if (cpu_ != nullptr) cpu_->HaltExecution(Dynarmic::HaltReason::UserDefined2);
    }

    AOT32MemoryArena& memory_;
    AOT32ExternalRuntime* external_ = nullptr;
    Dynarmic::A32::Jit* cpu_ = nullptr;
    uint64_t tickBudget_ = 0;
    uint64_t totalTicks_ = 0;
    uint64_t sliceTicks_ = 0;
    Boundary boundary_;
};

void loadState(const Arm32State& state, Dynarmic::A32::Jit& cpu, UserCP15& cp15) {
    auto& registers = cpu.Regs();
    for (size_t i = 0; i < state.r.size(); ++i) registers[i] = state.r[i];
    registers[13] = state.sp;
    registers[14] = state.lr;
    registers[15] = state.pc;
    cpu.SetCpsr(state.cpsr);
    cpu.ExtRegs() = state.ext;
    cpu.SetFpscr(state.fpscr);
    cp15.loadThreadState(state);
}

void saveState(const Dynarmic::A32::Jit& cpu, UserCP15& cp15, Arm32State& state) {
    const auto& registers = cpu.Regs();
    for (size_t i = 0; i < state.r.size(); ++i) state.r[i] = registers[i];
    state.sp = registers[13];
    state.lr = registers[14];
    state.pc = registers[15];
    state.cpsr = cpu.Cpsr();
    state.ext = cpu.ExtRegs();
    state.fpscr = cpu.Fpscr();
    cp15.saveThreadState(state);
}

uint32_t platformTargetForBoundary(const Arm32State& state,
                                   AOT32ExternalRuntime& runtime) {
    // CallSVC observes architectural PC after the synthetic instruction. Since
    // platform tokens are four-byte aligned and currently materialize an ARM
    // SVC, PC-4 is the exact token that was fetched. Check the post-instruction
    // PC only afterwards: adjacent tokens are valid and choosing state.pc first
    // would incorrectly dispatch the next import. Keep PC-2 as a future-proof
    // fallback for a Thumb synthetic boundary.
    const std::array<uint32_t, 4> candidates = {
        state.pc >= 4 ? state.pc - 4U : 0U,
        state.pc >= 2 ? state.pc - 2U : 0U,
        state.pc,
        state.lr & ~1U,
    };
    for (uint32_t candidate : candidates) {
        if (runtime.ownsTarget(candidate)) return candidate;
    }
    return 0;
}

#endif
}  // namespace

bool DynarmicA32Backend::available() noexcept {
#if defined(MOSAIC_LEGACY32_DYNARMIC)
    return true;
#else
    return false;
#endif
}

core::Status DynarmicA32Backend::run(Arm32State& state,
                                     AOT32MemoryArena& memory,
                                     Darwin32SyscallDispatcher& syscalls,
                                     const DynarmicA32RunConfig& config,
                                     DynarmicA32RunResult& result) {
    result = {};
#if !defined(MOSAIC_LEGACY32_DYNARMIC)
    (void)state; (void)memory; (void)syscalls; (void)config;
    return unsupported("Legacy32 Dynarmic A32 backend is not enabled in this build");
#else
    if (config.tickBudget == 0) return invalid("Dynarmic A32 tick budget is zero");
    if (!memory.validate(state.pc, 2, MemoryAccess::Execute)) {
        return invalid("Dynarmic A32 entry PC is not executable guest memory");
    }

    Callbacks callbacks(memory, config.externalRuntime, config.tickBudget);
    Dynarmic::ExclusiveMonitor exclusiveMonitor{1U};
    Dynarmic::A32::UserConfig userConfig{.callbacks = &callbacks};
    userConfig.processor_id = 0U;
    userConfig.global_monitor = &exclusiveMonitor;
    userConfig.arch_version = Dynarmic::A32::ArchVersion::v7;
    userConfig.always_little_endian = true;
    userConfig.define_unpredictable_behaviour = false;
    userConfig.enable_cycle_counting = true;
    auto cp15 = std::make_shared<UserCP15>();
    userConfig.coprocessors[15] = cp15;

    Dynarmic::A32::Jit cpu(userConfig);
    callbacks.attach(cpu);
    loadState(state, cpu, *cp15);

    for (;;) {
        callbacks.clearBoundary();
        cpu.ClearHalt(Dynarmic::HaltReason::UserDefined1);
        cpu.ClearHalt(Dynarmic::HaltReason::UserDefined2);
        cpu.ClearHalt(Dynarmic::HaltReason::UserDefined3);
        const Dynarmic::HaltReason halt = cpu.Run();
        saveState(cpu, *cp15, state);
        result.finalPC = state.pc;
        result.ticksExecuted = callbacks.ticks();

        const Boundary& boundary = callbacks.boundary();
        if (boundary.kind == Boundary::Kind::Fault ||
            Dynarmic::Has(halt, Dynarmic::HaltReason::UserDefined2)) {
            const char* reason = boundary.diagnostic.empty()
                ? "ARM32 guest faulted in Dynarmic" : boundary.diagnostic.c_str();
            char diagnostic[320]{};
            std::snprintf(diagnostic, sizeof(diagnostic),
                          "%s [fault=%08x pc=%08x lr=%08x sp=%08x]", reason,
                          boundary.pc, state.pc, state.lr, state.sp);
            result.diagnostic = diagnostic;
            return core::Status::error(core::StatusCode::InternalError,
                                       result.diagnostic);
        }

        if (boundary.kind == Boundary::Kind::SVC) {
            if (boundary.immediate == kSyntheticPlatformSVC &&
                config.externalRuntime != nullptr) {
                const uint32_t target = platformTargetForBoundary(
                    state, *config.externalRuntime);
                if (target == 0) {
                    return core::Status::error(core::StatusCode::IntegrityFailure,
                                               "Dynarmic platform boundary lost its import token");
                }
                auto status = config.externalRuntime->invoke(target, state);
                if (!status) return status;
                AOT32ProcessExit processExit;
                if (config.externalRuntime->consumeProcessExit(processExit)) {
                    result.exited = true;
                    result.exitCode = processExit.exitCode;
                    result.finalPC = state.pc;
                    return core::Status::ok();
                }
                AOT32GuestTransfer transfer;
                if (config.externalRuntime->consumeGuestTransfer(transfer)) {
                    if (transfer.targetAddress == 0) {
                        return core::Status::error(core::StatusCode::IntegrityFailure,
                                                   "Dynarmic external runtime requested a null guest transfer");
                    }
                    state.pc = transfer.targetAddress & ~1U;
                    state.setThumb((transfer.targetAddress & 1U) != 0);
                } else {
                    const uint32_t rawReturn = state.lr;
                    state.pc = rawReturn & ~1U;
                    state.setThumb((rawReturn & 1U) != 0);
                }
            } else {
                SyscallOutcome outcome;
                auto status = syscalls.dispatch(state, boundary.immediate, outcome);
                if (!status) return status;
                if (outcome.stopRequested) {
                    result.exited = true;
                    result.exitCode = outcome.exitCode;
                    result.finalPC = state.pc;
                    return core::Status::ok();
                }
            }
            // A successfully handled syscall/platform import is observable
            // forward progress. Renew the watchdog slice while preserving the
            // cumulative tick count for diagnostics and profiling.
            callbacks.resetSliceBudget();
            loadState(state, cpu, *cp15);
            continue;
        }

        if (Dynarmic::Has(halt, Dynarmic::HaltReason::UserDefined3) ||
            callbacks.sliceTicks() >= config.tickBudget) {
            result.diagnostic = "ARM32 guest exhausted the Dynarmic no-boundary watchdog budget";
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       result.diagnostic);
        }

        if (!halt) {
            result.diagnostic = "Dynarmic A32 stopped without a runtime boundary";
        } else {
            result.diagnostic = "Dynarmic A32 stopped for an unexpected halt reason";
        }
        return core::Status::error(core::StatusCode::InternalError,
                                   result.diagnostic);
    }
#endif
}

}  // namespace mosaic::legacy32
