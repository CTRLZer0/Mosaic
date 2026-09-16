// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/TranslatedBridgeABI.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
bool runAtomicBatchContract() {
    alignas(16) std::array<uint32_t, 2> targetCode{
        0x8B010000U, // add x0, x0, x1
        0xD65F03C0U, // ret
    };
    const uint64_t target = reinterpret_cast<uint64_t>(targetCode.data());

    mosaic::exec::AArch64HostCallBridge bridge;
    mosaic::exec::TranslatedBridgeABI abi;
    abi.callingConvention = mosaic::exec::TranslatedBridgeCallingConvention::DarwinC;
    abi.result = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.argumentCount = 2;
    abi.arguments[0] = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.arguments[1] = mosaic::exec::TranslatedBridgeValueClass::GPR;

    uint64_t trampoline = 0;
    auto status = bridge.bindTailCall(
        "mosaic.test.dynamic-map-batch", abi,
        [target, &targetCode](mosaic::exec::AArch64GuestServiceCallFrame& frame) {
            if (frame.memoryMapper == nullptr) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::Unsupported,
                    "guest executor does not support live memory mapping");
            }
            const std::array<mosaic::exec::AArch64GuestMemoryRegion, 2> batch{{
                {target, reinterpret_cast<uint8_t*>(targetCode.data()), sizeof(targetCode),
                 mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Execute},
                {target + sizeof(uint32_t),
                 reinterpret_cast<uint8_t*>(targetCode.data()) + sizeof(uint32_t), sizeof(uint32_t),
                 mosaic::exec::GuestMemoryAccess::Read},
            }};
            if (frame.memoryMapper->mapRegions(batch)) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::InternalError,
                    "overlapping mapping batch was partially accepted");
            }
            auto mapped = frame.memoryMapper->mapRegion(batch.front());
            if (!mapped)
                return mapped;
            frame.scratch16 = target;
            return mosaic::core::Status::ok();
        },
        trampoline);
    if (!status)
        return false;

    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    if (executor == nullptr)
        return false;
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{bridge.memoryRegion()};
    mosaic::exec::AArch64GuestCall call;
    call.entryPoint = trampoline;
    call.arguments[0] = 20;
    call.arguments[1] = 22;
    call.argumentCount = 2;
    call.serviceDispatcher = &bridge;
    mosaic::exec::AArch64GuestCallResult result;
    status = executor->invoke(call, memory, result);
    return status && result.x0 == 42;
}

bool runIdempotentEnsureContract() {
    alignas(16) std::array<uint32_t, 2> targetCode{
        0x8B010000U, // add x0, x0, x1
        0xD65F03C0U, // ret
    };
    alignas(16) std::array<uint32_t, 2> conflictingBacking{
        0xD2800A80U, // mov x0, #84
        0xD65F03C0U, // ret
    };
    const uint64_t target = reinterpret_cast<uint64_t>(targetCode.data());

    mosaic::exec::AArch64HostCallBridge bridge;
    mosaic::exec::TranslatedBridgeABI abi;
    abi.callingConvention = mosaic::exec::TranslatedBridgeCallingConvention::DarwinC;
    abi.result = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.argumentCount = 2;
    abi.arguments[0] = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.arguments[1] = mosaic::exec::TranslatedBridgeValueClass::GPR;

    uint64_t trampoline = 0;
    auto status = bridge.bindTailCall(
        "mosaic.test.dynamic-map-ensure", abi,
        [target, &targetCode, &conflictingBacking, &bridge](
            mosaic::exec::AArch64GuestServiceCallFrame& frame) {
            if (frame.memoryMapper == nullptr) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::Unsupported,
                    "guest executor does not support live memory mapping");
            }
            const mosaic::exec::AArch64GuestMemoryRegion targetRegion{
                target, reinterpret_cast<uint8_t*>(targetCode.data()), sizeof(targetCode),
                mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Execute};
            const std::array<mosaic::exec::AArch64GuestMemoryRegion, 2> catalog{{
                bridge.memoryRegion(), targetRegion,
            }};
            auto mapped = frame.memoryMapper->ensureRegions(catalog);
            if (!mapped) return mapped;
            mapped = frame.memoryMapper->ensureRegions(catalog);
            if (!mapped) return mapped;

            const mosaic::exec::AArch64GuestMemoryRegion conflict{
                target, reinterpret_cast<uint8_t*>(conflictingBacking.data()),
                sizeof(conflictingBacking),
                mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Execute};
            if (frame.memoryMapper->ensureRegions(
                    std::span<const mosaic::exec::AArch64GuestMemoryRegion>(&conflict, 1))) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::InternalError,
                    "idempotent mapping accepted conflicting host backing");
            }
            frame.scratch16 = target;
            return mosaic::core::Status::ok();
        },
        trampoline);
    if (!status) return false;

    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    if (executor == nullptr) return false;
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{bridge.memoryRegion()};
    mosaic::exec::AArch64GuestCall call;
    call.entryPoint = trampoline;
    call.arguments[0] = 20;
    call.arguments[1] = 22;
    call.argumentCount = 2;
    call.serviceDispatcher = &bridge;
    mosaic::exec::AArch64GuestCallResult result;
    status = executor->invoke(call, memory, result);
    return status && result.x0 == 42;
}

} // namespace

int main() {
    if (!mosaic::exec::dynarmicAArch64GuestExecutorAvailable())
        return EXIT_FAILURE;
    if (!runAtomicBatchContract())
        return EXIT_FAILURE;
    if (!runIdempotentEnsureContract())
        return EXIT_FAILURE;
    std::cout << "Dynarmic AArch64 dynamic-map contracts passed\n";
    return EXIT_SUCCESS;
}
