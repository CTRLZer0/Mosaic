#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>

#if defined(_WIN32)
#include <Windows.h>
#endif

namespace {

bool runSmoke(uint32_t firstInstruction, uint64_t expectedX0) {
    alignas(16) std::array<uint32_t, 2> code{
        firstInstruction,
        0xD65F03C0U,  // ret
    };

    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    if (!executor) {
        std::cerr << "Dynarmic A64 executor is unavailable\n";
        return false;
    }

    const uint64_t base = reinterpret_cast<uint64_t>(code.data());
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        {base, reinterpret_cast<uint8_t*>(code.data()), sizeof(code),
         mosaic::exec::GuestMemoryAccess::Read |
             mosaic::exec::GuestMemoryAccess::Execute},
    };
    mosaic::exec::AArch64GuestCall call;
    call.entryPoint = base;

    mosaic::exec::AArch64GuestCallResult result;
    const auto status = executor->invoke(call, memory, result);
    if (!status) {
        std::cerr << "guest invocation failed: " << status.message << '\n';
        return false;
    }
    if (result.x0 != expectedX0) {
        std::cerr << "unexpected X0: " << result.x0 << " expected " << expectedX0 << '\n';
        return false;
    }
    return true;
}

bool runHostCallBridgeSmoke() {
    mosaic::exec::AArch64HostCallBridge bridge;
    uint64_t trampoline = 0;
    auto status = bridge.bind("mosaic.test.add", [](auto& registers) {
        registers[0] += registers[1];
        return mosaic::core::Status::ok();
    }, trampoline);
    if (!status) {
        std::cerr << "bridge bind failed: " << status.message << '\n';
        return false;
    }

    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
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

bool runTailCallBridgeSmoke() {
    alignas(16) std::array<uint32_t, 2> targetCode{
        0x8B010000U,  // add x0, x0, x1
        0xD65F03C0U,  // ret
    };
    const uint64_t target = reinterpret_cast<uint64_t>(targetCode.data());

    mosaic::exec::AArch64HostCallBridge bridge;
    mosaic::exec::TranslatedBridgeABI abi;
    abi.callingConvention = mosaic::exec::TranslatedBridgeCallingConvention::DarwinObjectiveCMessage;
    abi.result = mosaic::exec::TranslatedBridgeValueClass::Dynamic;
    abi.argumentCount = 2;
    abi.arguments[0] = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.arguments[1] = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.runtimeSignature = true;

    uint64_t trampoline = 0;
    auto status = bridge.bindTailCall(
        "mosaic.test.tail", abi,
        [target](mosaic::exec::AArch64GuestServiceCallFrame& frame) {
            frame.scratch16 = target;
            return mosaic::core::Status::ok();
        }, trampoline);
    if (!status) return false;

    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {target, reinterpret_cast<uint8_t*>(targetCode.data()), sizeof(targetCode),
         mosaic::exec::GuestMemoryAccess::Read |
             mosaic::exec::GuestMemoryAccess::Execute},
    };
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

bool runDynamicMapTailCallSmoke() {
    alignas(16) std::array<uint32_t, 2> targetCode{
        0x8B010000U,  // add x0, x0, x1
        0xD65F03C0U,  // ret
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
        "mosaic.test.dynamic-map", abi,
        [target, &targetCode](mosaic::exec::AArch64GuestServiceCallFrame& frame) {
            if (frame.memoryMapper == nullptr) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::Unsupported,
                    "guest executor does not support live memory mapping");
            }
            auto mapped = frame.memoryMapper->mapRegion({
                target, reinterpret_cast<uint8_t*>(targetCode.data()), sizeof(targetCode),
                mosaic::exec::GuestMemoryAccess::Read |
                    mosaic::exec::GuestMemoryAccess::Execute});
            if (!mapped) return mapped;
            frame.scratch16 = target;
            return mosaic::core::Status::ok();
        }, trampoline);
    if (!status) return false;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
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

bool runTypedHostCallBridgeSmoke() {
    constexpr uint64_t kIndirectResult = 0x12345000ULL;
    mosaic::exec::AArch64HostCallBridge bridge;
    mosaic::exec::TranslatedBridgeABI abi;
    abi.callingConvention = mosaic::exec::TranslatedBridgeCallingConvention::DarwinC;
    abi.result = mosaic::exec::TranslatedBridgeValueClass::Vector128;
    abi.argumentCount = 2;
    abi.arguments[0] = mosaic::exec::TranslatedBridgeValueClass::GPR;
    abi.arguments[1] = mosaic::exec::TranslatedBridgeValueClass::Vector128;

    uint64_t trampoline = 0;
    auto status = bridge.bind(
        "mosaic.test.typed", abi,
        [=](mosaic::exec::AArch64GuestServiceCallFrame& frame) {
            if (frame.indirectResult != kIndirectResult) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::InternalError,
                    "AAPCS64 indirect-result register x8 was not preserved");
            }
            frame.generalPurpose[0] += 5;
            frame.vectors[0][0] += 7;
            frame.vectors[0][1] ^= 0x55AA55AA55AA55AAULL;
            return mosaic::core::Status::ok();
        },
        trampoline);
    if (!status) return false;

    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{bridge.memoryRegion()};
    mosaic::exec::AArch64GuestCall call;
    call.entryPoint = trampoline;
    call.arguments[0] = 37;
    call.argumentCount = 1;
    call.indirectResultAddress = kIndirectResult;
    call.vectorArguments[0] = {10, 0x1122334455667788ULL};
    call.vectorArgumentCount = 1;
    call.serviceDispatcher = &bridge;

    mosaic::exec::AArch64GuestCallResult result;
    status = executor->invoke(call, memory, result);
    return status && result.x0 == 42 && result.v0[0] == 17 &&
           result.v0[1] == (0x1122334455667788ULL ^ 0x55AA55AA55AA55AAULL);
}

bool runRcpcLoadAcquireSmoke() {
    struct Case { uint32_t opcode; uint64_t expected; };
    constexpr uint64_t value = 0x11223344556677a5ULL;
    const std::array<Case, 4> cases{{
        {0x38BFC000U, 0xA5U},
        {0x78BFC000U, 0x77A5U},
        {0xB8BFC000U, 0x556677A5U},
        {0xF8BFC000U, value},
    }};
    for (const auto& item : cases) {
        alignas(16) std::array<uint32_t, 2> code{item.opcode, 0xD65F03C0U};
        alignas(8) uint64_t storage = value;
        auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
        if (!executor) return false;
        const uint64_t codeBase = reinterpret_cast<uint64_t>(code.data());
        const uint64_t dataBase = reinterpret_cast<uint64_t>(&storage);
        std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
            {codeBase, reinterpret_cast<uint8_t*>(code.data()), sizeof(code),
             mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Execute},
            {dataBase, reinterpret_cast<uint8_t*>(&storage), sizeof(storage),
             mosaic::exec::GuestMemoryAccess::Read},
        };
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = codeBase;
        call.arguments[0] = dataBase;
        call.argumentCount = 1;
        mosaic::exec::AArch64GuestCallResult result;
        const auto status = executor->invoke(call, memory, result);
        if (!status || result.x0 != item.expected) return false;
    }
    return true;
}


bool runLseAtomicSmoke() {
    auto runCase = [](uint32_t atomicOpcode, uint32_t resultMove,
                      uint64_t initial, uint64_t arg1, uint64_t arg2,
                      uint64_t expectedResult, uint64_t expectedStorage) {
        alignas(16) std::array<uint32_t, 3> code{
            atomicOpcode, resultMove, 0xD65F03C0U};
        alignas(8) uint64_t storage = initial;
        auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
        if (!executor) return false;
        const uint64_t codeBase = reinterpret_cast<uint64_t>(code.data());
        const uint64_t dataBase = reinterpret_cast<uint64_t>(&storage);
        std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
            {codeBase, reinterpret_cast<uint8_t*>(code.data()), sizeof(code),
             mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Execute},
            {dataBase, reinterpret_cast<uint8_t*>(&storage), sizeof(storage),
             mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write},
        };
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = codeBase;
        call.arguments[0] = dataBase;
        call.arguments[1] = arg1;
        call.arguments[2] = arg2;
        call.argumentCount = 3;
        mosaic::exec::AArch64GuestCallResult result;
        const auto status = executor->invoke(call, memory, result);
        return status && result.x0 == expectedResult && storage == expectedStorage;
    };

    if (!runCase(0xB8E10002U, 0xAA0203E0U,
                 10, 5, 0, 10, 15)) return false;  // ldaddal w1,w2,[x0]
    if (!runCase(0xF8E18002U, 0xAA0203E0U,
                 10, 42, 0, 10, 42)) return false; // swpal x1,x2,[x0]
    if (!runCase(0xC8E1FC02U, 0xAA0103E0U,
                 10, 10, 42, 10, 42)) return false; // casal x1,x2,[x0]
    constexpr uint64_t initialByte = 0x11223344556677A5ULL;
    constexpr uint64_t swappedByte = 0x112233445566773CULL;
    return runCase(0x08E1FC02U, 0xAA0103E0U,
                   initialByte, 0xA5, 0x3C, 0xA5, swappedByte); // casalb
}


#if defined(_WIN32)
bool runReservedBackingFaultSmoke() {
    alignas(16) std::array<uint32_t, 2> code{0xF9400000U, 0xD65F03C0U};
    void* reserved = VirtualAlloc(nullptr, 4096, MEM_RESERVE, PAGE_NOACCESS);
    if (reserved == nullptr) return false;
    const uint64_t codeBase = reinterpret_cast<uint64_t>(code.data());
    const uint64_t dataBase = reinterpret_cast<uint64_t>(reserved);
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        {codeBase, reinterpret_cast<uint8_t*>(code.data()), sizeof(code),
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Execute},
        {dataBase, reinterpret_cast<uint8_t*>(reserved), 4096, mosaic::exec::GuestMemoryAccess::Read},
    };
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    mosaic::exec::AArch64GuestCall call;
    call.entryPoint = codeBase;
    call.arguments[0] = dataBase;
    call.argumentCount = 1;
    mosaic::exec::AArch64GuestCallResult result;
    const auto status = executor->invoke(call, memory, result);
    VirtualFree(reserved, 0, MEM_RELEASE);
    return !status && status.message.find("inaccessible host backing") != std::string::npos;
}
#endif

}  // namespace

int main() {
    if (!mosaic::exec::dynarmicAArch64GuestExecutorAvailable()) return EXIT_FAILURE;
    if (!runSmoke(0x52800000U, 0)) return EXIT_FAILURE;   // mov w0, #0; ret
    if (!runSmoke(0x52800540U, 42)) return EXIT_FAILURE;  // mov w0, #42; ret
    if (!runHostCallBridgeSmoke()) return EXIT_FAILURE;
    if (!runTailCallBridgeSmoke()) return EXIT_FAILURE;
    if (!runDynamicMapTailCallSmoke()) return EXIT_FAILURE;
    if (!runTypedHostCallBridgeSmoke()) return EXIT_FAILURE;
    if (!runRcpcLoadAcquireSmoke()) return EXIT_FAILURE;
    if (!runLseAtomicSmoke()) return EXIT_FAILURE;
#if defined(_WIN32)
    if (!runReservedBackingFaultSmoke()) return EXIT_FAILURE;
#endif
    std::cout << "Dynarmic AArch64 smoke passed\n";
    return EXIT_SUCCESS;
}
