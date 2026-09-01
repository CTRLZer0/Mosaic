/*
 * Mosaic — Darwin x86-64 translated userspace bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/DarwinX86Runtime.h>

#include <cstring>
#include <limits>
#include <vector>

#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/exec/GuestStack.h>

namespace mosaic::dbt {
namespace {

constexpr size_t kMaximumVectorEntries = 4096;
constexpr size_t kMaximumCStringBytes = 256U * 1024U;
constexpr uint64_t kReturnSentinel = std::numeric_limits<uint64_t>::max();

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status collectEnvironment(char* const* envp,
                                std::vector<const char*>& strings) {
    strings.clear();
    if (envp == nullptr) return core::Status::ok();
    for (size_t index = 0; index < kMaximumVectorEntries; ++index) {
        if (envp[index] == nullptr) return core::Status::ok();
        strings.push_back(envp[index]);
    }
    return core::Status::error(core::StatusCode::Unsupported,
                               "Darwin guest environment exceeds entry limit");
}

core::Status copyCStringVector(exec::GuestStack& stack,
                               const exec::GuestAddressBias& bias,
                               const std::vector<const char*>& strings,
                               uint64_t& guestVectorAddress) {
    std::vector<uint64_t> guestPointers;
    guestPointers.reserve(strings.size() + 1U);
    for (const char* string : strings) {
        if (string == nullptr) return invalid("Darwin guest argument contains a null string");
        const size_t length = strnlen(string, kMaximumCStringBytes + 1U);
        if (length > kMaximumCStringBytes) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Darwin guest argument exceeds size limit");
        }
        void* hostString = nullptr;
        auto status = stack.push(string, length + 1U, 1U, hostString);
        if (!status) return status;
        guestPointers.push_back(
            bias.guestAddress(reinterpret_cast<uintptr_t>(hostString)));
    }
    guestPointers.push_back(0);

    void* hostVector = nullptr;
    const auto status = stack.push(guestPointers.data(),
                                   guestPointers.size() * sizeof(uint64_t),
                                   alignof(uint64_t), hostVector);
    if (!status) return status;
    guestVectorAddress =
        bias.guestAddress(reinterpret_cast<uintptr_t>(hostVector));
    return core::Status::ok();
}

uint8_t assignedHostRegister(const RegisterAssignment& assignment,
                             X86Register guest) {
    return assignment.gpr[static_cast<size_t>(guest)];
}

}  // namespace

core::Status DarwinX86Runtime::run(TranslatedExecutionSession& session,
                                   int argc,
                                   char* const* argv,
                                   char* const* envp,
                                   const DarwinX86RunOptions& options,
                                   DarwinX86RunResult& result) const {
    result = {};
    if (!session.isInitialized()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Darwin x86 runtime requires an initialized execution session");
    }
    if (session.description().header.guestABI !=
            static_cast<uint8_t>(GuestABI::DarwinX86_64) ||
        session.description().header.guestISA != static_cast<uint8_t>(GuestISA::X86_64)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated artifact does not use the Darwin x86-64 ABI");
    }
    if (argc < 0 || static_cast<size_t>(argc) > kMaximumVectorEntries ||
        (argc != 0 && argv == nullptr) || options.stackBytes == 0 ||
        options.maximumBlocks == 0) {
        return invalid("Darwin x86 runtime options or argv are invalid");
    }

    std::vector<const char*> argumentStrings;
    argumentStrings.reserve(static_cast<size_t>(argc));
    for (int index = 0; index < argc; ++index) {
        if (argv[index] == nullptr) return invalid("Darwin guest argv is truncated");
        argumentStrings.push_back(argv[index]);
    }
    std::vector<const char*> environmentStrings;
    auto status = collectEnvironment(envp, environmentStrings);
    if (!status) return status;

    exec::GuestStack stack;
    status = exec::GuestStack::allocate(options.stackBytes, stack);
    if (!status) return status;

    const auto& bias = session.addressBias();
    uint64_t guestArgv = 0;
    uint64_t guestEnvp = 0;
    status = copyCStringVector(stack, bias, argumentStrings, guestArgv);
    if (!status) return status;
    status = copyCStringVector(stack, bias, environmentStrings, guestEnvp);
    if (!status) return status;

    status = stack.alignCursor(16U);
    if (!status) return status;
    void* hostReturnAddress = nullptr;
    status = stack.push(&kReturnSentinel, sizeof(kReturnSentinel),
                        alignof(uint64_t), hostReturnAddress);
    if (!status) return status;
    const uint64_t guestStackPointer =
        bias.guestAddress(reinterpret_cast<uintptr_t>(hostReturnAddress));

    RegisterAssignment assignment;
    status = registerAssignmentFor(TranslationProfile::darwinX86_64ToAArch64(), assignment);
    if (!status) return status;

    TranslatedExecutionState state;
    status = session.reset(state);
    if (!status) return status;
    state.host.gpr[assignedHostRegister(assignment, X86Register::RDI)] =
        static_cast<uint64_t>(argc);
    state.host.gpr[assignedHostRegister(assignment, X86Register::RSI)] = guestArgv;
    state.host.gpr[assignedHostRegister(assignment, X86Register::RDX)] = guestEnvp;
    state.host.gpr[assignment.guestStackRegister] = guestStackPointer;
    state.host.gpr[assignedHostRegister(assignment, X86Register::RBP)] = 0;

    const uint8_t rax = assignedHostRegister(assignment, X86Register::RAX);
    for (uint64_t step = 0; step < options.maximumBlocks; ++step) {
        DispatchDecision decision;
        status = session.executeOne(state, decision);
        if (!status) return status;

        if (decision.action == DispatchAction::AOTCoverageFailure) {
            result.executedBlocks = step;
            result.guestPC = decision.guestPC;
            if (decision.guestPC == kReturnSentinel) {
                result.reason = DarwinX86StopReason::Returned;
                result.exitCode = static_cast<int32_t>(state.host.gpr[rax]);
            } else {
                result.reason = DarwinX86StopReason::AOTCoverageFailure;
            }
            return core::Status::ok();
        }

        result.executedBlocks = step + 1U;
        result.guestPC = state.guestPC;
        if (decision.action == DispatchAction::RuntimeExit) {
            result.reason = DarwinX86StopReason::RuntimeExit;
            result.runtimeExitKind = decision.runtimeExitKind;
            result.runtimeValue = state.host.gpr[rax];
            return core::Status::ok();
        }
    }

    result.reason = DarwinX86StopReason::StepLimit;
    result.guestPC = state.guestPC;
    result.executedBlocks = options.maximumBlocks;
    return core::Status::ok();
}

}  // namespace mosaic::dbt
