// Mosaic — Win32 libSystem provider adapter contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32LibSystemProvider.h"
#include "windows/Win32PThreadPolicy.h"

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DarwinBridgeABI.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

}  // namespace

int main() {
    namespace exec = mosaic::exec;
    namespace runtime = mosaic::runtime::detail;

    require(runtime::isWin32LibSystemInstallName("/usr/lib/libSystem.B.dylib"),
            "Darwin libSystem install name is recognized");
    require(runtime::isWin32LibSystemInstallName("@rpath/MSys.framework/MSys"),
            "MSys facade install name is recognized");
    require(runtime::isWin32LibSystemInstallName("/usr/lib/libresolv.9.dylib"),
            "Darwin libresolv install name shares the system provider");
    require(!runtime::isWin32LibSystemInstallName("/usr/lib/libobjc.A.dylib"),
            "non-libSystem provider is rejected");

    constexpr char kEnvironmentProbe[] = "MOSAIC_TEST_GUEST_ENV_ISOLATION";
    char* originalEnvironment = nullptr;
    size_t originalEnvironmentLength = 0;
    const bool hadOriginalEnvironment =
        _dupenv_s(&originalEnvironment, &originalEnvironmentLength, kEnvironmentProbe) == 0 &&
        originalEnvironment != nullptr;
    const std::string savedEnvironment = hadOriginalEnvironment ? originalEnvironment : "";
    std::free(originalEnvironment);
    require(_putenv_s(kEnvironmentProbe, "host-value") == 0,
            "host environment probe is installed");

    auto state = runtime::makeWin32LibSystemProviderState();
    require(state != nullptr, "libSystem provider state is created");
    exec::AArch64HostCallBridge bridge;
    uint64_t guestAddress = 0;
    bool handled = false;
    mosaic::core::Status status = mosaic::core::Status::ok();

    uint64_t lifetimeTrampoline = 0;
    {
        std::string temporaryIdentity = "_pthread_self";
        auto lifetimeBind = runtime::bindWin32LibSystemProviderSymbol(
            temporaryIdentity, bridge, state, lifetimeTrampoline, handled);
        require(lifetimeBind && handled && lifetimeTrampoline != 0,
                "pthread trampoline binds from a temporary symbol identity");
    }
    auto lifetimeExecutor = exec::makeDynarmicAArch64GuestExecutor();
    require(lifetimeExecutor != nullptr,
            "Dynarmic executor is available for provider lifetime test");
    std::vector<exec::AArch64GuestMemoryRegion> lifetimeMemory{bridge.memoryRegion()};
    exec::AArch64GuestCall lifetimeCall;
    lifetimeCall.entryPoint = lifetimeTrampoline;
    lifetimeCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult lifetimeResult;
    auto lifetimeStatus = lifetimeExecutor->invoke(
        lifetimeCall, lifetimeMemory, lifetimeResult);
    require(lifetimeStatus && lifetimeResult.x0 != 0,
            "provider trampoline owns its symbol identity after bind returns");

    uint64_t seenFunction = 0, seenArgument = 0, seenDso = 0;
    int atExitCalls = 0;
    runtime::Win32GuestDynamicLoader loader;
    loader.atExit = [&](uint64_t function, uint64_t argument, uint64_t dso) {
        seenFunction = function;
        seenArgument = argument;
        seenDso = dso;
        ++atExitCalls;
        return mosaic::core::Status::ok();
    };
    std::atomic<bool> pthreadInvoked{false};
    uint64_t execEntryPoint = 0;
    loader.execute = [&](exec::AArch64GuestServiceCallFrame&, uint64_t,
                         std::string_view path, uint64_t& entryPoint) {
        require(path == "/guest/bin/env-probe", "execve forwards the guest executable path");
        entryPoint = execEntryPoint;
        return mosaic::core::Status::ok();
    };
    const auto contractThread = std::this_thread::get_id();
    uint64_t dispatchBlockInvoke = 0, dispatchBlockArgument = 0;
    int dispatchBlockCalls = 0;
    loader.invokeGuest = [&](uint64_t function, uint64_t argument, size_t stackSize, uint64_t& result) {
        if (function == 0x55550000ULL) {
            require(stackSize == 0, "dispatch block invocation uses the default stack");
            ++dispatchBlockCalls;
            dispatchBlockInvoke = function;
            dispatchBlockArgument = argument;
            result = 0;
            return mosaic::core::Status::ok();
        }
        require(function == 0x44440000ULL, "pthread forwards the guest start routine");
        require(stackSize == 0, "pthread default attributes preserve the default guest stack request");
        require(std::this_thread::get_id() != contractThread, "pthread start routine runs on a host thread");
        pthreadInvoked.store(true, std::memory_order_release);
        result = argument ^ 0x55aa55aa55aa55aaULL;
        return mosaic::core::Status::ok();
    };
    uint64_t onceFunctionSeen = 0, onceContextSeen = 0;
    size_t onceArgumentCountSeen = 0;
    int onceCalls = 0;
    loader.invokeGuestArgs = [&](uint64_t function,
                                 const std::array<uint64_t, 8>& arguments,
                                 size_t argumentCount, size_t stackSize,
                                 uint64_t& result) {
        require(stackSize == 0, "dispatch_once_f callback uses the default stack");
        ++onceCalls;
        onceFunctionSeen = function;
        onceContextSeen = argumentCount > 0 ? arguments[0] : 0;
        onceArgumentCountSeen = argumentCount;
        result = 0;
        return mosaic::core::Status::ok();
    };
    status = runtime::configureWin32LibSystemDynamicLoader(state, std::move(loader));
    require(static_cast<bool>(status), "libSystem dynamic loader configuration succeeds");

    uint64_t getenvTrampoline = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_getenv", bridge, state, getenvTrampoline, handled);
    require(status && handled && getenvTrampoline != 0,
            "getenv binds through the isolated guest environment");

    std::array<char, sizeof(kEnvironmentProbe)> getenvName{};
    std::memcpy(getenvName.data(), kEnvironmentProbe, sizeof(kEnvironmentProbe));
    std::vector<exec::AArch64GuestMemoryRegion> getenvMemory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(getenvName.data()),
         reinterpret_cast<uint8_t*>(getenvName.data()), getenvName.size(),
         exec::GuestMemoryAccess::Read}};
    exec::AArch64GuestCall getenvCall;
    getenvCall.entryPoint = getenvTrampoline;
    getenvCall.arguments[0] = reinterpret_cast<uint64_t>(getenvName.data());
    getenvCall.argumentCount = 1;
    getenvCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult getenvResult;
    auto getenvStatus = lifetimeExecutor->invoke(getenvCall, getenvMemory, getenvResult);
    require(getenvStatus && getenvResult.x0 != 0 &&
                std::string_view(reinterpret_cast<const char*>(getenvResult.x0)) == "host-value",
            "guest getenv inherits the host snapshot at provider creation");

    struct alignas(8) ExecEnvironmentFixture {
        std::array<uint64_t, 2> argv{};
        std::array<uint64_t, 2> envp{};
        std::array<char, 21> path{};
        std::array<char, 51> environment{};
    } execFixture;
    constexpr char kExecPath[] = "/guest/bin/env-probe";
    constexpr char kGuestEnvironment[] = "MOSAIC_TEST_GUEST_ENV_ISOLATION=guest-value";
    std::memcpy(execFixture.path.data(), kExecPath, sizeof(kExecPath));
    std::memcpy(execFixture.environment.data(), kGuestEnvironment, sizeof(kGuestEnvironment));
    execFixture.argv[0] = reinterpret_cast<uint64_t>(execFixture.path.data());
    execFixture.envp[0] = reinterpret_cast<uint64_t>(execFixture.environment.data());
    alignas(16) std::array<uint32_t, 1> execCode{0xD65F03C0U}; // ret
    execEntryPoint = reinterpret_cast<uint64_t>(execCode.data());

    uint64_t execveTrampoline = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_execve", bridge, state, execveTrampoline, handled);
    require(status && handled && execveTrampoline != 0,
            "execve binds through the libSystem lifecycle adapter");
    std::vector<exec::AArch64GuestMemoryRegion> execMemory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(&execFixture), reinterpret_cast<uint8_t*>(&execFixture),
         sizeof(execFixture), exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {execEntryPoint, reinterpret_cast<uint8_t*>(execCode.data()), sizeof(execCode),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Execute}};
    exec::AArch64GuestCall execCall;
    execCall.entryPoint = execveTrampoline;
    execCall.arguments[0] = reinterpret_cast<uint64_t>(execFixture.path.data());
    execCall.arguments[1] = reinterpret_cast<uint64_t>(execFixture.argv.data());
    execCall.arguments[2] = reinterpret_cast<uint64_t>(execFixture.envp.data());
    execCall.argumentCount = 3;
    execCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult execResult;
    auto execStatus = lifetimeExecutor->invoke(execCall, execMemory, execResult);
    require(static_cast<bool>(execStatus),
            "execve handoff completes with a mapped guest entry point");

    getenvMemory[0] = bridge.memoryRegion();
    getenvResult = {};
    getenvStatus = lifetimeExecutor->invoke(getenvCall, getenvMemory, getenvResult);
    require(getenvStatus && getenvResult.x0 != 0 &&
                std::string_view(reinterpret_cast<const char*>(getenvResult.x0)) == "guest-value",
            "guest getenv observes the environment committed by execve");
    char* hostEnvironment = nullptr;
    size_t hostEnvironmentLength = 0;
    require(_dupenv_s(&hostEnvironment, &hostEnvironmentLength, kEnvironmentProbe) == 0 &&
                hostEnvironment != nullptr && std::string_view(hostEnvironment) == "host-value",
            "guest execve cannot mutate the Mosaic host environment");
    std::free(hostEnvironment);

    uint64_t pthreadCreate = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_pthread_create", bridge, state, pthreadCreate, handled);
    require(status && handled && pthreadCreate != 0,
            "pthread_create binds through the libSystem lifecycle adapter");
    uint64_t pthreadJoin = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_pthread_join", bridge, state, pthreadJoin, handled);
    require(status && handled && pthreadJoin != 0,
            "pthread_join binds through the libSystem lifecycle adapter");
    std::array<uint64_t, 2> pthreadStorage{};
    std::vector<exec::AArch64GuestMemoryRegion> pthreadMemory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(pthreadStorage.data()),
         reinterpret_cast<uint8_t*>(pthreadStorage.data()), sizeof(pthreadStorage),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
    exec::AArch64GuestCall pthreadCreateCall;
    pthreadCreateCall.entryPoint = pthreadCreate;
    pthreadCreateCall.arguments[0] = reinterpret_cast<uint64_t>(&pthreadStorage[0]);
    pthreadCreateCall.arguments[1] = 0;
    pthreadCreateCall.arguments[2] = 0x44440000ULL;
    pthreadCreateCall.arguments[3] = 0x123456789abcdef0ULL;
    pthreadCreateCall.argumentCount = 4;
    pthreadCreateCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult pthreadCreateResult;
    auto pthreadStatus = lifetimeExecutor->invoke(
        pthreadCreateCall, pthreadMemory, pthreadCreateResult);
    require(pthreadStatus && pthreadCreateResult.x0 == 0 && pthreadStorage[0] != 0,
            "pthread_create returns a stable opaque Darwin pthread_t");
    exec::AArch64GuestCall pthreadJoinCall;
    pthreadJoinCall.entryPoint = pthreadJoin;
    pthreadJoinCall.arguments[0] = pthreadStorage[0];
    pthreadJoinCall.arguments[1] = reinterpret_cast<uint64_t>(&pthreadStorage[1]);
    pthreadJoinCall.argumentCount = 2;
    pthreadJoinCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult pthreadJoinResult;
    pthreadStatus = lifetimeExecutor->invoke(pthreadJoinCall, pthreadMemory, pthreadJoinResult);
    require(pthreadStatus && pthreadJoinResult.x0 == 0 &&
                pthreadInvoked.load(std::memory_order_acquire) &&
                pthreadStorage[1] == (0x123456789abcdef0ULL ^ 0x55aa55aa55aa55aaULL),
            "pthread_join waits for the guest routine and returns its result");

    const uint64_t firstPThreadToken = pthreadStorage[0];
    pthreadStorage = {};
    pthreadCreateCall.arguments[3] = 0xabcdef0123456789ULL;
    pthreadCreateResult = {};
    pthreadStatus = lifetimeExecutor->invoke(
        pthreadCreateCall, pthreadMemory, pthreadCreateResult);
    require(pthreadStatus && pthreadCreateResult.x0 == 0 && pthreadStorage[0] != 0 &&
                pthreadStorage[0] != firstPThreadToken,
            "pthread_create returns non-reused opaque thread tokens");

    pthreadJoinCall.arguments[0] = pthreadStorage[0];
    pthreadJoinCall.arguments[1] = 0xdeadbeefULL;
    pthreadJoinResult = {};
    pthreadStatus = lifetimeExecutor->invoke(pthreadJoinCall, pthreadMemory, pthreadJoinResult);
    require(pthreadStatus && pthreadJoinResult.x0 == 22,
            "pthread_join rejects an unmapped result pointer before consuming the thread");

    pthreadJoinCall.arguments[1] = reinterpret_cast<uint64_t>(&pthreadStorage[1]);
    pthreadJoinResult = {};
    pthreadStatus = lifetimeExecutor->invoke(pthreadJoinCall, pthreadMemory, pthreadJoinResult);
    require(pthreadStatus && pthreadJoinResult.x0 == 0 &&
                pthreadStorage[1] == (0xabcdef0123456789ULL ^ 0x55aa55aa55aa55aaULL),
            "pthread_join remains retryable after an invalid result pointer");

    uint64_t pthreadAttrInit = 0, pthreadAttrSetStackSize = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_pthread_attr_init", bridge, state, pthreadAttrInit, handled);
    require(status && handled && pthreadAttrInit != 0,
            "pthread_attr_init binds through the bounded attribute registry");
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_pthread_attr_setstacksize", bridge, state, pthreadAttrSetStackSize, handled);
    require(status && handled && pthreadAttrSetStackSize != 0,
            "pthread_attr_setstacksize binds through the bounded attribute registry");

    std::array<uint8_t, 64> pthreadAttrStorage{};
    std::vector<exec::AArch64GuestMemoryRegion> pthreadAttrMemory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(pthreadAttrStorage.data()), pthreadAttrStorage.data(),
         pthreadAttrStorage.size(), exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
    exec::AArch64GuestCall pthreadAttrCall;
    pthreadAttrCall.entryPoint = pthreadAttrInit;
    pthreadAttrCall.arguments[0] = reinterpret_cast<uint64_t>(pthreadAttrStorage.data());
    pthreadAttrCall.argumentCount = 1;
    pthreadAttrCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult pthreadAttrResult;
    pthreadStatus = lifetimeExecutor->invoke(pthreadAttrCall, pthreadAttrMemory, pthreadAttrResult);
    require(pthreadStatus && pthreadAttrResult.x0 == 0,
            "pthread_attr_init accepts writable guest attribute storage");

    pthreadAttrCall.entryPoint = pthreadAttrSetStackSize;
    pthreadAttrCall.arguments[1] = runtime::kMaximumPThreadStackBytes + 1U;
    pthreadAttrCall.argumentCount = 2;
    pthreadAttrResult = {};
    pthreadStatus = lifetimeExecutor->invoke(pthreadAttrCall, pthreadAttrMemory, pthreadAttrResult);
    require(pthreadStatus && pthreadAttrResult.x0 == 22,
            "pthread_attr_setstacksize rejects stacks above the runtime maximum");

    uint64_t pthreadCondTimedWait = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_pthread_cond_timedwait", bridge, state, pthreadCondTimedWait, handled);
    require(status && handled && pthreadCondTimedWait != 0,
            "pthread_cond_timedwait binds through the translated pthread primitives");

    uint64_t pthreadAttrSetQoS = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_pthread_attr_set_qos_class_np", bridge, state, pthreadAttrSetQoS, handled);
    require(status && handled && pthreadAttrSetQoS != 0,
            "pthread_attr_set_qos_class_np binds through the attribute registry");
    pthreadAttrCall.entryPoint = pthreadAttrSetQoS;
    pthreadAttrCall.arguments[0] = reinterpret_cast<uint64_t>(pthreadAttrStorage.data());
    pthreadAttrCall.arguments[1] = 33;  // QOS_CLASS_USER_INTERACTIVE
    pthreadAttrCall.arguments[2] = 5;
    pthreadAttrCall.argumentCount = 3;
    pthreadAttrMemory[0] = bridge.memoryRegion();
    pthreadAttrResult = {};
    pthreadStatus = lifetimeExecutor->invoke(pthreadAttrCall, pthreadAttrMemory, pthreadAttrResult);
    require(pthreadStatus && pthreadAttrResult.x0 == 0,
            "pthread_attr_set_qos_class_np records an advisory QoS class");

    uint64_t atExitTrampoline = 0;
    handled = false;
    auto atExitBind = runtime::bindWin32LibSystemProviderSymbol(
        "___cxa_atexit", bridge, state, atExitTrampoline, handled);
    require(atExitBind && handled && atExitTrampoline != 0,
            "__cxa_atexit binds through the libSystem provider");
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_exit", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "Mach-O _exit binds after Darwin symbol normalization");
    std::vector<exec::AArch64GuestMemoryRegion> atExitMemory{bridge.memoryRegion()};
    exec::AArch64GuestCall atExitCall;
    atExitCall.entryPoint = atExitTrampoline;
    atExitCall.arguments[0] = 0x11110000ULL;
    atExitCall.arguments[1] = 0x22220000ULL;
    atExitCall.arguments[2] = 0x33330000ULL;
    atExitCall.argumentCount = 3;
    atExitCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult atExitResult;
    auto atExitStatus = lifetimeExecutor->invoke(atExitCall, atExitMemory, atExitResult);
    require(atExitStatus && atExitResult.x0 == 0 && atExitCalls == 1 &&
                seenFunction == 0x11110000ULL && seenArgument == 0x22220000ULL &&
                seenDso == 0x33330000ULL,
            "__cxa_atexit forwards destructor, object and DSO to the runtime hook");


    handled = false;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "__exit", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "the Darwin _exit import binds to the fatal exit trap");

    handled = false;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "___stack_chk_fail", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "stack protector failure remains a typed libSystem bridge");

    handled = false;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "___chkstk_darwin", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "Darwin stack probe binds as a translated intrinsic");
    const auto probeABI = bridge.abiFor("___chkstk_darwin");
    require(probeABI.has_value() && probeABI->callingConvention ==
                exec::TranslatedBridgeCallingConvention::Unspecified,
            "Darwin stack probe does not pretend to use the C ABI");

    const auto providerData = runtime::win32LibSystemProviderData(state);
    require(providerData.heapAddress != 0 && providerData.heapSize >= 64U * 1024U * 1024U,
            "libSystem exposes a mapped translated guest heap");
    require(providerData.resolverStateAddress != 0 && providerData.resolverStateSize == 552,
            "libSystem exposes the Darwin 64-bit resolver state layout");

    handled = false;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "__res", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress == providerData.resolverStateAddress,
            "Darwin _res data symbol resolves to provider-owned state");

    uint64_t resolverInit = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_res_9_ninit", bridge, state, resolverInit, handled);
    require(status && handled && resolverInit != 0,
            "res_9_ninit binds through the typed resolver facade");
    std::vector<exec::AArch64GuestMemoryRegion> resolverMemory{
        bridge.memoryRegion(),
        {providerData.resolverStateAddress,
         reinterpret_cast<uint8_t*>(providerData.resolverStateAddress),
         providerData.resolverStateSize,
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
    exec::AArch64GuestCall resolverCall;
    resolverCall.entryPoint = resolverInit;
    resolverCall.arguments[0] = providerData.resolverStateAddress;
    resolverCall.argumentCount = 1;
    resolverCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult resolverResult;
    auto resolverStatus = lifetimeExecutor->invoke(
        resolverCall, resolverMemory, resolverResult);
    require(resolverStatus && resolverResult.x0 == 0,
            "res_9_ninit initializes a writable Darwin resolver state");
    int32_t resolverDefaults[2]{};
    std::memcpy(resolverDefaults,
                reinterpret_cast<const void*>(providerData.resolverStateAddress),
                sizeof(resolverDefaults));
    require(resolverDefaults[0] == 5 && resolverDefaults[1] == 4,
            "Darwin resolver retransmit/retry defaults are initialized");

    uint64_t exp2Trampoline = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_exp2", bridge, state, exp2Trampoline, handled);
    require(status && handled && exp2Trampoline != 0,
            "exp2 binds through the typed Darwin math facade");
    exec::AArch64GuestCall exp2Call;
    exp2Call.entryPoint = exp2Trampoline;
    exp2Call.vectorArguments[0][0] = std::bit_cast<uint64_t>(3.0);
    exp2Call.vectorArgumentCount = 1;
    exp2Call.serviceDispatcher = &bridge;
    lifetimeMemory[0] = bridge.memoryRegion();
    exec::AArch64GuestCallResult exp2Result;
    auto exp2Status = lifetimeExecutor->invoke(
        exp2Call, lifetimeMemory, exp2Result);
    const double exp2Value = std::bit_cast<double>(exp2Result.v0[0]);
    require(exp2Status && std::abs(exp2Value - 8.0) < 1e-12,
            "exp2 preserves the Darwin ARM64 FP argument/result ABI");

    uint64_t hypotTrampoline = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_hypot", bridge, state, hypotTrampoline, handled);
    require(status && handled && hypotTrampoline != 0,
            "hypot binds through the typed Darwin math facade");
    exec::AArch64GuestCall hypotCall;
    hypotCall.entryPoint = hypotTrampoline;
    hypotCall.vectorArguments[0][0] = std::bit_cast<uint64_t>(3.0);
    hypotCall.vectorArguments[1][0] = std::bit_cast<uint64_t>(4.0);
    hypotCall.vectorArgumentCount = 2;
    hypotCall.serviceDispatcher = &bridge;
    lifetimeMemory[0] = bridge.memoryRegion();
    exec::AArch64GuestCallResult hypotResult;
    auto hypotStatus = lifetimeExecutor->invoke(
        hypotCall, lifetimeMemory, hypotResult);
    const double hypotValue = std::bit_cast<double>(hypotResult.v0[0]);
    require(hypotStatus && std::abs(hypotValue - 5.0) < 1e-12,
            "hypot preserves two FP arguments through v0/v1");

    for (const std::string_view symbol : {
             "__NSConcreteGlobalBlock", "__NSConcreteStackBlock",
             "__NSConcreteMallocBlock", "__NSConcreteAutoBlock",
             "__NSConcreteFinalizingBlock"}) {
        handled = false;
        guestAddress = 0;
        status = runtime::bindWin32LibSystemProviderSymbol(
            symbol, bridge, state, guestAddress, handled);
        std::string_view className = symbol;
        className.remove_prefix(1);
        void* blockClass = mosaic::objc::nativeClass(className);
        require(status && handled && guestAddress != 0 &&
                    guestAddress == reinterpret_cast<uint64_t>(blockClass),
                "libSystem concrete Block storage is owned by libobjc2");
        require(mosaic::objc::isWindowsHostSubclassOf(
                    blockClass, mosaic::objc::nativeClass("NSObject")),
                "libobjc2 concrete Block class preserves NSObject ancestry");
    }

    uint64_t strncpyTrampoline = 0;
    handled = false;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_strncpy", bridge, state, strncpyTrampoline, handled);
    require(status && handled && strncpyTrampoline != 0, "strncpy binds through string facade");
    std::vector<uint8_t> strncpySource{'a', 'b', 'c', 0};
    std::vector<uint8_t> strncpyDestination(6, 0xCC);
    std::vector<exec::AArch64GuestMemoryRegion> strncpyMemory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(strncpySource.data()), strncpySource.data(), strncpySource.size(), exec::GuestMemoryAccess::Read},
        {reinterpret_cast<uint64_t>(strncpyDestination.data()), strncpyDestination.data(), strncpyDestination.size(),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
    exec::AArch64GuestCall strncpyCall;
    strncpyCall.entryPoint = strncpyTrampoline;
    strncpyCall.arguments[0] = reinterpret_cast<uint64_t>(strncpyDestination.data());
    strncpyCall.arguments[1] = reinterpret_cast<uint64_t>(strncpySource.data());
    strncpyCall.arguments[2] = strncpyDestination.size();
    strncpyCall.argumentCount = 3;
    strncpyCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult strncpyResult;
    auto strncpyStatus = lifetimeExecutor->invoke(strncpyCall, strncpyMemory, strncpyResult);
    require(strncpyStatus && strncpyResult.x0 == reinterpret_cast<uint64_t>(strncpyDestination.data()) &&
                strncpyDestination == std::vector<uint8_t>({'a', 'b', 'c', 0, 0, 0}),
            "strncpy copies and zero-pads guest memory with Darwin semantics");

    // ---- POSIX file, directory and process surface ----------------------
    const auto libSystemData = runtime::win32LibSystemProviderData(state);
    require(libSystemData.heapAddress != 0 && libSystemData.heapSize != 0,
            "libSystem provider publishes its guest heap");
    const exec::AArch64GuestMemoryRegion providerHeapRegion{
        libSystemData.heapAddress,
        reinterpret_cast<uint8_t*>(libSystemData.heapAddress),
        libSystemData.heapSize,
        exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write};

    auto bindSurface = [&](std::string_view name) {
        handled = false;
        guestAddress = 0;
        const auto bindStatus = runtime::bindWin32LibSystemProviderSymbol(
            name, bridge, state, guestAddress, handled);
        if (!(bindStatus && handled && guestAddress != 0)) {
            std::cerr << "failure: POSIX surface symbol did not bind: " << name
                      << " status=" << bindStatus.message
                      << " handled=" << handled << '\n';
            std::exit(1);
        }
        return guestAddress;
    };
    auto invokeSurface = [&](uint64_t entry,
                             std::initializer_list<uint64_t> arguments,
                             std::vector<exec::AArch64GuestMemoryRegion> regions = {}) {
        std::vector<exec::AArch64GuestMemoryRegion> memory{
            bridge.memoryRegion(), providerHeapRegion};
        memory.insert(memory.end(), regions.begin(), regions.end());
        exec::AArch64GuestCall call;
        call.entryPoint = entry;
        require(arguments.size() <= call.arguments.size(),
                "POSIX surface call fits the guest argument registers");
        size_t index = 0;
        for (const uint64_t argument : arguments) call.arguments[index++] = argument;
        call.argumentCount = index;
        call.serviceDispatcher = &bridge;
        exec::AArch64GuestCallResult result;
        const auto callStatus = lifetimeExecutor->invoke(call, memory, result);
        require(static_cast<bool>(callStatus), "POSIX surface call executes");
        return result.x0;
    };

    // ---- libdispatch once predicates ------------------------------------
    // Swift's Lazy<T> tests the predicate word against -1, so completion must
    // store ~0 rather than 1.
    {
        std::array<uint64_t, 2> onceStorage{};
        const uint64_t predicateAddress =
            reinterpret_cast<uint64_t>(&onceStorage[0]);
        const uint64_t contextStorage =
            reinterpret_cast<uint64_t>(&onceStorage[1]);
        const exec::AArch64GuestMemoryRegion onceRegion{
            reinterpret_cast<uint64_t>(onceStorage.data()),
            reinterpret_cast<uint8_t*>(onceStorage.data()), sizeof(onceStorage),
            exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write};
        const uint64_t dispatchOnceF = bindSurface("_dispatch_once_f");
        onceCalls = 0;
        require(invokeSurface(dispatchOnceF,
                              {predicateAddress, contextStorage, 0x66667777ULL},
                              {onceRegion}) == 0 &&
                    onceStorage[0] == ~uint64_t{0} && onceCalls == 1 &&
                    onceFunctionSeen == 0x66667777ULL &&
                    onceContextSeen == contextStorage &&
                    onceArgumentCountSeen == 1,
                "dispatch_once_f runs its callback and stamps the Swift Lazy sentinel");
        require(invokeSurface(dispatchOnceF,
                              {predicateAddress, contextStorage, 0x88889999ULL},
                              {onceRegion}) == 0 &&
                    onceCalls == 1,
                "dispatch_once_f skips an already completed predicate");

        struct alignas(8) DispatchOnceBlock {
            uint64_t isa = 0;
            uint64_t flags = 0;
            uint64_t invoke = 0x55550000ULL;
        } onceBlock;
        std::array<uint64_t, 2> blockPredicate{};
        const uint64_t blockPredicateAddress =
            reinterpret_cast<uint64_t>(&blockPredicate[0]);
        const uint64_t blockAddress = reinterpret_cast<uint64_t>(&onceBlock);
        std::vector<exec::AArch64GuestMemoryRegion> blockMemory{
            {reinterpret_cast<uint64_t>(&onceBlock),
             reinterpret_cast<uint8_t*>(&onceBlock), sizeof(onceBlock),
             exec::GuestMemoryAccess::Read},
            {reinterpret_cast<uint64_t>(blockPredicate.data()),
             reinterpret_cast<uint8_t*>(blockPredicate.data()),
             sizeof(blockPredicate),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
        const uint64_t dispatchOnce = bindSurface("_dispatch_once");
        dispatchBlockCalls = 0;
        require(invokeSurface(dispatchOnce, {blockPredicateAddress, blockAddress},
                              blockMemory) == 0 &&
                    blockPredicate[0] == ~uint64_t{0} &&
                    dispatchBlockCalls == 1 && dispatchBlockInvoke == 0x55550000ULL &&
                    dispatchBlockArgument == blockAddress,
                "dispatch_once invokes its block once and stamps the Swift sentinel");
        require(invokeSurface(dispatchOnce, {blockPredicateAddress, blockAddress},
                              blockMemory) == 0 &&
                    dispatchBlockCalls == 1,
                "dispatch_once skips an already completed block predicate");

        const uint64_t dispatchSyncF = bindSurface("_dispatch_sync_f");
        dispatchBlockCalls = 0;
        dispatchBlockInvoke = 0;
        dispatchBlockArgument = 0;
        (void)invokeSurface(dispatchSyncF,
                            {0x1000ULL, 0x22223333ULL, 0x55550000ULL});
        require(dispatchBlockCalls == 1 &&
                    dispatchBlockInvoke == 0x55550000ULL &&
                    dispatchBlockArgument == 0x22223333ULL,
                "dispatch_sync_f invokes work(context) with context before function");
    }

    // ---- ARMv8.1 LSE compare-and-swap pair fallback --------------------
    {
        alignas(16) std::array<uint64_t, 2> caspStorage{};
        alignas(16) std::array<uint32_t, 3> caspCode{
            0x48227c80U,  // casp x2, x3, x0, x1, [x4]
            0xAA0203E0U,  // mov x0, x2
            0xD65F03C0U,  // ret
        };
        std::vector<exec::AArch64GuestMemoryRegion> caspMemory{
            bridge.memoryRegion(),
            {reinterpret_cast<uint64_t>(caspCode.data()),
             reinterpret_cast<uint8_t*>(caspCode.data()),
             caspCode.size() * sizeof(uint32_t),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Execute},
            {reinterpret_cast<uint64_t>(caspStorage.data()),
             reinterpret_cast<uint8_t*>(caspStorage.data()), sizeof(caspStorage),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        };
        exec::AArch64GuestCall caspCall;
        caspCall.entryPoint = reinterpret_cast<uint64_t>(caspCode.data());
        caspCall.argumentCount = 5;
        caspCall.serviceDispatcher = &bridge;
        const uint64_t expectedOldLow = 0x1111222233334444ULL;
        const uint64_t expectedOldHigh = 0x5555666677778888ULL;
        const uint64_t desiredLow = 0xAAAABBBBCCCCDDDDULL;
        const uint64_t desiredHigh = 0xEEEEFFFF00001111ULL;
        auto invokeCasp = [&]() {
            exec::AArch64GuestCallResult result;
            const auto callStatus =
                lifetimeExecutor->invoke(caspCall, caspMemory, result);
            return std::pair<decltype(callStatus), uint64_t>{callStatus, result.x0};
        };
        auto prepareCaspCall = [&](uint64_t compareLow, uint64_t compareHigh) {
            caspStorage = {expectedOldLow, expectedOldHigh};
            caspCall.arguments = {};
            caspCall.arguments[0] = desiredLow;
            caspCall.arguments[1] = desiredHigh;
            caspCall.arguments[2] = compareLow;
            caspCall.arguments[3] = compareHigh;
            caspCall.arguments[4] =
                reinterpret_cast<uint64_t>(caspStorage.data());
        };
        prepareCaspCall(expectedOldLow, expectedOldHigh);
        auto [successStatus, successResult] = invokeCasp();
        require(successStatus && successResult == expectedOldLow &&
                    caspStorage[0] == desiredLow &&
                    caspStorage[1] == desiredHigh,
                "CASP stores the pair when both compare registers match");
        prepareCaspCall(expectedOldLow ^ 1U, expectedOldHigh);
        auto [mismatchStatus, mismatchResult] = invokeCasp();
        require(mismatchStatus && mismatchResult == expectedOldLow &&
                    caspStorage[0] == expectedOldLow &&
                    caspStorage[1] == expectedOldHigh,
                "CASP leaves memory unchanged and returns the old pair on mismatch");

        alignas(16) std::array<uint32_t, 2> casp32Storage{};
        alignas(16) std::array<uint32_t, 3> casp32Code{
            0x08227c80U,  // casp w2, w3, w0, w1, [x4]
            0xAA0203E0U,  // mov x0, x2
            0xD65F03C0U,  // ret
        };
        casp32Storage = {0x12345678U, 0x9abcdef0U};
        std::vector<exec::AArch64GuestMemoryRegion> casp32Memory{
            bridge.memoryRegion(),
            {reinterpret_cast<uint64_t>(casp32Code.data()),
             reinterpret_cast<uint8_t*>(casp32Code.data()),
             casp32Code.size() * sizeof(uint32_t),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Execute},
            {reinterpret_cast<uint64_t>(casp32Storage.data()),
             reinterpret_cast<uint8_t*>(casp32Storage.data()),
             sizeof(casp32Storage),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        };
        exec::AArch64GuestCall casp32Call;
        casp32Call.entryPoint = reinterpret_cast<uint64_t>(casp32Code.data());
        casp32Call.arguments = {};
        casp32Call.arguments[0] = 0xdeadbeefULL;
        casp32Call.arguments[1] = 0xfeedfaceULL;
        casp32Call.arguments[2] = 0x12345678ULL;
        casp32Call.arguments[3] = 0x9abcdef0ULL;
        casp32Call.arguments[4] = reinterpret_cast<uint64_t>(casp32Storage.data());
        casp32Call.argumentCount = 5;
        casp32Call.serviceDispatcher = &bridge;
        exec::AArch64GuestCallResult casp32Result;
        auto casp32Status = lifetimeExecutor->invoke(
            casp32Call, casp32Memory, casp32Result);
        require(casp32Status && casp32Result.x0 == 0x12345678ULL &&
                    casp32Storage[0] == 0xdeadbeefU &&
                    casp32Storage[1] == 0xfeedfaceU,
                "32-bit CASP swaps the 32-bit pair and returns zero-extended values");
    }

    // ---- Mach-O section lookup and symbol callback lifetime ------------
    {
        std::vector<uint8_t> macho(0x1100, 0);
        auto put32 = [&](size_t offset, uint32_t value) {
            std::memcpy(macho.data() + offset, &value, sizeof(value));
        };
        auto put64 = [&](size_t offset, uint64_t value) {
            std::memcpy(macho.data() + offset, &value, sizeof(value));
        };
        auto putName = [&](size_t offset, std::string_view name) {
            std::memcpy(macho.data() + offset, name.data(),
                        std::min(name.size(), size_t{16}));
        };
        put32(0, 0xfeedfacfU);
        put32(4, 0x0100000cU);
        put32(12, 2);
        put32(16, 2);
        put32(20, 72 + 152);
        // __PAGEZERO: fileoff == 0 but filesize == 0, so it must not be
        // mistaken for the segment that contains the Mach-O header.
        const size_t pageZero = 32;
        put32(pageZero, 0x19);
        put32(pageZero + 4, 72);
        putName(pageZero + 8, "__PAGEZERO");
        put64(pageZero + 32, 0x100000000ULL);
        // __TEXT with one __swift5_proto section whose data lives at +0x1000.
        const size_t text = 32 + 72;
        put32(text, 0x19);
        put32(text + 4, 152);
        putName(text + 8, "__TEXT");
        put64(text + 24, 0x100000000ULL);
        put64(text + 32, 0x2000);
        put64(text + 40, 0);
        put64(text + 48, 0x2000);
        put32(text + 56, 7);
        put32(text + 60, 5);
        put32(text + 64, 1);
        const size_t section = text + 72;
        putName(section, "__swift5_proto");
        putName(section + 16, "__TEXT");
        put64(section + 32, 0x100001000ULL);
        put64(section + 40, 16);
        put32(section + 48, 0x1000);
        put32(section + 52, 3);
        putName(0x600, "__TEXT");
        putName(0x610, "__swift5_proto");
        putName(0x630, "__missing");
        for (size_t index = 0; index < 16; ++index) {
            macho[0x1000 + index] = static_cast<uint8_t>(0xA0 + index);
        }
        const exec::AArch64GuestMemoryRegion machoRegion{
            reinterpret_cast<uint64_t>(macho.data()), macho.data(), macho.size(),
            exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write};
        uint64_t getSectionData = 0;
        {
            std::string temporaryIdentity = "_getsectiondata";
            handled = false;
            status = runtime::bindWin32LibSystemProviderSymbol(
                temporaryIdentity, bridge, state, getSectionData, handled);
            require(status && handled && getSectionData != 0,
                    "getsectiondata binds from a temporary symbol identity");
        }
        uint64_t getSegmentData = 0;
        handled = false;
        status = runtime::bindWin32LibSystemProviderSymbol(
            "_getsegmentdata", bridge, state, getSegmentData, handled);
        require(status && handled && getSegmentData != 0,
                "getsegmentdata binds through the libSystem provider");
        const uint64_t headerAddress = reinterpret_cast<uint64_t>(macho.data());
        const uint64_t sizeAddress = reinterpret_cast<uint64_t>(macho.data() + 0x620);
        auto readSize = [&]() {
            uint64_t value = 0;
            std::memcpy(&value, macho.data() + 0x620, sizeof(value));
            return value;
        };
        require(invokeSurface(getSectionData,
                              {headerAddress,
                               reinterpret_cast<uint64_t>(macho.data() + 0x600),
                               reinterpret_cast<uint64_t>(macho.data() + 0x610),
                               sizeAddress},
                              {machoRegion}) == headerAddress + 0x1000 &&
                    readSize() == 16,
                "getsectiondata resolves a main-executable section past __PAGEZERO");
        require(invokeSurface(getSectionData,
                              {headerAddress,
                               reinterpret_cast<uint64_t>(macho.data() + 0x600),
                               reinterpret_cast<uint64_t>(macho.data() + 0x630),
                               sizeAddress},
                              {machoRegion}) == 0 &&
                    readSize() == 0,
                "getsectiondata clears the size and returns NULL for missing sections");
        require(invokeSurface(getSegmentData,
                              {headerAddress,
                               reinterpret_cast<uint64_t>(macho.data() + 0x600),
                               sizeAddress},
                              {machoRegion}) == headerAddress &&
                    readSize() == 0x2000,
                "getsegmentdata resolves __TEXT without relying on __PAGEZERO");
    }

    const std::filesystem::path scratchDirectory =
        std::filesystem::temp_directory_path() / "mosaic-libsystem-posix-surface";
    std::error_code scratchError;
    std::filesystem::remove_all(scratchDirectory, scratchError);
    std::filesystem::create_directories(scratchDirectory / "inner", scratchError);
    require(!scratchError, "POSIX surface scratch directory is created");
    const std::string sampleText = "mosaic-posix\n";
    const std::filesystem::path sampleFile = scratchDirectory / "sample.txt";
    {
        std::ofstream sample(sampleFile, std::ios::binary | std::ios::trunc);
        sample << sampleText;
    }
    require(std::filesystem::exists(sampleFile), "POSIX surface sample file is written");

    std::string samplePathBytes = sampleFile.string();
    samplePathBytes.push_back('\0');
    std::string scratchPathBytes = scratchDirectory.string();
    scratchPathBytes.push_back('\0');
    const exec::AArch64GuestMemoryRegion samplePathRegion{
        reinterpret_cast<uint64_t>(samplePathBytes.data()),
        reinterpret_cast<uint8_t*>(samplePathBytes.data()), samplePathBytes.size(),
        exec::GuestMemoryAccess::Read};
    const exec::AArch64GuestMemoryRegion scratchPathRegion{
        reinterpret_cast<uint64_t>(scratchPathBytes.data()),
        reinterpret_cast<uint8_t*>(scratchPathBytes.data()), scratchPathBytes.size(),
        exec::GuestMemoryAccess::Read};

    const uint64_t openEntry = bindSurface("_open");
    const uint64_t readEntry = bindSurface("_read");
    const uint64_t lseekEntry = bindSurface("_lseek");
    const uint64_t fstatEntry = bindSurface("_fstat");
    const uint64_t statEntry = bindSurface("_stat");
    const uint64_t lstatEntry = bindSurface("_lstat");
    const uint64_t closedirEntry = bindSurface("_closedir");
    const uint64_t errorEntry = bindSurface("___error");
    auto darwinErrno = [&]() {
        return *reinterpret_cast<int*>(
            static_cast<uintptr_t>(invokeSurface(errorEntry, {})));
    };

    const uint64_t descriptor = invokeSurface(
        openEntry,
        {reinterpret_cast<uint64_t>(samplePathBytes.data()), 0, 0},
        {samplePathRegion});
    require(descriptor != ~uint64_t{0} && descriptor <= 0x7fffffff,
            "open returns a guest descriptor for an existing file");

    std::vector<uint8_t> fileBytes(64, 0xCC);
    const uint64_t fileBytesAddress = reinterpret_cast<uint64_t>(fileBytes.data());
    const uint64_t readCount = invokeSurface(
        readEntry, {descriptor, fileBytesAddress, fileBytes.size()},
        {{fileBytesAddress, fileBytes.data(), fileBytes.size(),
          exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}});
    require(readCount == sampleText.size() &&
                std::memcmp(fileBytes.data(), sampleText.data(), sampleText.size()) == 0,
            "read fills a guest buffer from the host file");
    require(invokeSurface(lseekEntry, {descriptor, 0, 0}) == 0,
            "lseek rewinds a guest descriptor");

    auto statField = [](const std::vector<uint8_t>& buffer, size_t offset,
                        size_t width) {
        uint64_t value = 0;
        std::memcpy(&value, buffer.data() + offset, width);
        return value;
    };
    std::vector<uint8_t> statBytes(144, 0xAA);
    const uint64_t statBytesAddress = reinterpret_cast<uint64_t>(statBytes.data());
    const exec::AArch64GuestMemoryRegion statRegion{
        statBytesAddress, statBytes.data(), statBytes.size(),
        exec::GuestMemoryAccess::Write};
    require(invokeSurface(fstatEntry, {descriptor, statBytesAddress}, {statRegion}) == 0,
            "fstat succeeds for an open guest descriptor");
    // Darwin st_mode combines the file-type bits with the permission bits.
    const auto modeType = [&](const std::vector<uint8_t>& buffer) {
        return static_cast<uint32_t>(statField(buffer, 4, 2)) & 0xF000U;
    };
    const auto modePermissions = [&](const std::vector<uint8_t>& buffer) {
        return static_cast<uint32_t>(statField(buffer, 4, 2)) & 0x0FFFU;
    };
    require(modeType(statBytes) == 0x8000 &&
                modePermissions(statBytes) == 0644,
            "fstat reports Darwin S_IFREG plus host permission bits in st_mode");
    require(statField(statBytes, 96, 8) == sampleText.size(),
            "fstat reports the Darwin st_size");
    require(statField(statBytes, 112, 4) == 4096,
            "fstat reports the Darwin st_blksize");

    std::vector<uint8_t> directoryStatBytes(144, 0xAA);
    const uint64_t directoryStatAddress =
        reinterpret_cast<uint64_t>(directoryStatBytes.data());
    const exec::AArch64GuestMemoryRegion directoryStatRegion{
        directoryStatAddress, directoryStatBytes.data(), directoryStatBytes.size(),
        exec::GuestMemoryAccess::Write};
    require(invokeSurface(statEntry,
                          {reinterpret_cast<uint64_t>(scratchPathBytes.data()),
                           directoryStatAddress},
                          {scratchPathRegion, directoryStatRegion}) == 0,
            "stat succeeds for a directory path");
    require(modeType(directoryStatBytes) == 0x4000 &&
                modePermissions(directoryStatBytes) == 0755,
            "stat reports Darwin S_IFDIR plus executable directory bits");

    std::vector<uint8_t> linkStatBytes(144, 0xAA);
    const uint64_t linkStatAddress = reinterpret_cast<uint64_t>(linkStatBytes.data());
    const exec::AArch64GuestMemoryRegion linkStatRegion{
        linkStatAddress, linkStatBytes.data(), linkStatBytes.size(),
        exec::GuestMemoryAccess::Write};
    require(invokeSurface(lstatEntry,
                          {reinterpret_cast<uint64_t>(samplePathBytes.data()),
                           linkStatAddress},
                          {samplePathRegion, linkStatRegion}) == 0,
            "lstat succeeds for a regular file");
    require(modeType(linkStatBytes) == 0x8000,
            "lstat reports Darwin S_IFREG for a regular file");

    std::string missingPathBytes = (scratchDirectory / "missing.txt").string();
    missingPathBytes.push_back('\0');
    const exec::AArch64GuestMemoryRegion missingPathRegion{
        reinterpret_cast<uint64_t>(missingPathBytes.data()),
        reinterpret_cast<uint8_t*>(missingPathBytes.data()), missingPathBytes.size(),
        exec::GuestMemoryAccess::Read};
    std::vector<uint8_t> missingStatBytes(144, 0xAA);
    const uint64_t missingStatAddress =
        reinterpret_cast<uint64_t>(missingStatBytes.data());
    const exec::AArch64GuestMemoryRegion missingStatRegion{
        missingStatAddress, missingStatBytes.data(), missingStatBytes.size(),
        exec::GuestMemoryAccess::Write};
    require(invokeSurface(statEntry, {reinterpret_cast<uint64_t>(missingPathBytes.data()),
                                      missingStatAddress},
                          {missingPathRegion, missingStatRegion}) == ~uint64_t{0},
            "stat reports a missing path as a failure");
    require(darwinErrno() == 2, "stat reports ENOENT through Darwin errno");

    const uint64_t opendirEntry = bindSurface("_opendir");
    const uint64_t readdirEntry = bindSurface("_readdir");
    const uint64_t directoryToken = invokeSurface(
        opendirEntry, {reinterpret_cast<uint64_t>(scratchPathBytes.data())},
        {scratchPathRegion});
    require(directoryToken != 0, "opendir returns an opaque directory token");
    auto readDirectoryEntry = [&]() {
        const uint64_t entryAddress = invokeSurface(readdirEntry, {directoryToken});
        if (entryAddress == 0) return std::string();
        return std::string(reinterpret_cast<const char*>(
            static_cast<uintptr_t>(entryAddress) + 21));
    };
    require(readDirectoryEntry() == ".", "readdir returns the dot entry first");
    require(readDirectoryEntry() == "..", "readdir returns the dot-dot entry second");
    require(readDirectoryEntry() == "inner",
            "readdir lists directory entries in sorted order");
    require(readDirectoryEntry() == "sample.txt", "readdir lists the sample file");
    require(readDirectoryEntry().empty(), "readdir reports the end of the directory");
    require(invokeSurface(closedirEntry, {directoryToken}) == 0,
            "closedir releases the directory token");
    require(invokeSurface(closedirEntry, {directoryToken}) == ~uint64_t{0} &&
                darwinErrno() == 9,
            "closedir rejects a stale directory token with EBADF");

    const uint64_t getgidEntry = bindSurface("_getgid");
    const uint64_t seteuidEntry = bindSurface("_seteuid");
    const uint64_t setegidEntry = bindSurface("_setegid");
    const uint64_t strerrorEntry = bindSurface("_strerror");
    const uint64_t dup2Entry = bindSurface("_dup2");
    const uint64_t pipeEntry = bindSurface("_pipe");
    const uint64_t forkEntry = bindSurface("_fork");
    const uint64_t execlEntry = bindSurface("_execl");
    const uint64_t closeEntry = bindSurface("_close");
    const uint64_t aslVlogEntry = bindSurface("_asl_vlog");

    require(invokeSurface(getgidEntry, {}) == 20,
            "getgid reports the interactive staff group");
    require(invokeSurface(seteuidEntry, {501}) == 0,
            "seteuid accepts Mosaic's interactive identity");
    require(invokeSurface(seteuidEntry, {0}) == ~uint64_t{0} && darwinErrno() == 1,
            "seteuid rejects privilege changes with EPERM");
    require(invokeSurface(setegidEntry, {20}) == 0,
            "setegid accepts the staff group");
    require(invokeSurface(setegidEntry, {0}) == ~uint64_t{0} && darwinErrno() == 1,
            "setegid rejects group changes with EPERM");

    const uint64_t messageAddress = invokeSurface(strerrorEntry, {2});
    require(messageAddress != 0 &&
                std::string(reinterpret_cast<const char*>(
                    static_cast<uintptr_t>(messageAddress))) ==
                    "No such file or directory",
            "strerror renders the Darwin text into provider-owned storage");

    require(invokeSurface(dup2Entry, {descriptor, 100}) == 100,
            "dup2 returns the new Darwin descriptor");
    require(invokeSurface(fstatEntry, {100, statBytesAddress}, {statRegion}) == 0,
            "the duplicated descriptor keeps the file status");
    require(_close(100) == 0, "the duplicated host descriptor is closed");

    std::vector<uint8_t> pipeBytes(2 * sizeof(int32_t), 0);
    const uint64_t pipeBytesAddress = reinterpret_cast<uint64_t>(pipeBytes.data());
    const exec::AArch64GuestMemoryRegion pipeRegion{
        pipeBytesAddress, pipeBytes.data(), pipeBytes.size(),
        exec::GuestMemoryAccess::Write};
    require(invokeSurface(pipeEntry, {pipeBytesAddress}, {pipeRegion}) == 0,
            "pipe succeeds");
    int pipeDescriptors[2] = {-1, -1};
    std::memcpy(pipeDescriptors, pipeBytes.data(), sizeof(pipeDescriptors));
    require(_write(pipeDescriptors[1], "p", 1) == 1,
            "the pipe write side accepts a byte");
    char pipeByte = 0;
    require(_read(pipeDescriptors[0], &pipeByte, 1) == 1 && pipeByte == 'p',
            "the pipe read side returns the written byte");
    _close(pipeDescriptors[0]);
    _close(pipeDescriptors[1]);

    require(invokeSurface(forkEntry, {}) == ~uint64_t{0} && darwinErrno() == 78,
            "fork fails closed with ENOSYS");
    require(invokeSurface(execlEntry, {0, 0}) == ~uint64_t{0} && darwinErrno() == 78,
            "execl fails closed with ENOSYS");
    require(invokeSurface(aslVlogEntry, {0, 0, 0, 0, 0}) == 0,
            "asl_vlog is an accepted no-op");

    require(invokeSurface(closeEntry, {descriptor}) == 0,
            "close releases the guest descriptor");

    // ---- libSystem provider batch: sandbox data, math, strings, dyld ------
    auto readProviderSlotString = [&](std::string_view symbol) {
        handled = false;
        guestAddress = 0;
        status = runtime::bindWin32LibSystemProviderSymbol(
            symbol, bridge, state, guestAddress, handled);
        require(status && handled && guestAddress != 0,
                "libSystem data symbol binds");
        uint64_t textAddress = 0;
        std::memcpy(&textAddress, reinterpret_cast<const void*>(guestAddress),
                    sizeof(textAddress));
        require(textAddress != 0, "sandbox string constant holds a text pointer");
        return std::string(reinterpret_cast<const char*>(
            static_cast<uintptr_t>(textAddress)));
    };
    require(readProviderSlotString("_APP_SANDBOX_READ") ==
                "com.apple.app-sandbox.read",
            "APP_SANDBOX_READ carries the documented extension class");
    require(readProviderSlotString("_APP_SANDBOX_READ_WRITE") ==
                "com.apple.app-sandbox.read-write",
            "APP_SANDBOX_READ_WRITE carries the documented extension class");
    require(readProviderSlotString("_APP_SANDBOX_MACH") ==
                "com.apple.app-sandbox.mach",
            "APP_SANDBOX_MACH carries the documented extension class");
    require(readProviderSlotString("_IOS_SANDBOX_APPLICATION_GROUP") ==
                "com.apple.sandbox.application-group",
            "IOS_SANDBOX_APPLICATION_GROUP carries the documented class");

    const auto bindService = [&](std::string_view symbol) {
        handled = false;
        guestAddress = 0;
        const auto bindStatus = runtime::bindWin32LibSystemProviderSymbol(
            symbol, bridge, state, guestAddress, handled);
        require(bindStatus && handled && guestAddress != 0,
                "libSystem trampoline binds");
        return exec::AArch64HostCallBridge::kFirstService +
               static_cast<uint32_t>(bridge.size() - 1);
    };
    {
        const uint32_t floorService = bindService("_floor");
        exec::AArch64GuestServiceCallFrame mathFrame;
        const double input = 2.75;
        std::memcpy(mathFrame.vectors[0].data(), &input, sizeof(input));
        require(static_cast<bool>(bridge.dispatch(floorService, mathFrame)),
                "floor trampoline dispatches");
        double floorResult = 0.0;
        std::memcpy(&floorResult, mathFrame.vectors[0].data(),
                    sizeof(floorResult));
        require(floorResult == 2.0, "floor returns the greatest integer <= x");

        const uint32_t scalbnService = bindService("_scalbn");
        mathFrame = {};
        const double base = 1.5;
        std::memcpy(mathFrame.vectors[0].data(), &base, sizeof(base));
        mathFrame.generalPurpose[0] = 2;
        require(static_cast<bool>(bridge.dispatch(scalbnService, mathFrame)),
                "scalbn trampoline dispatches");
        double scaled = 0.0;
        std::memcpy(&scaled, mathFrame.vectors[0].data(), sizeof(scaled));
        require(scaled == 6.0, "scalbn scales by a power of two");

        const uint32_t nanService = bindService("_nan");
        mathFrame = {};
        require(static_cast<bool>(bridge.dispatch(nanService, mathFrame)),
                "nan trampoline dispatches");
        double nanValue = 0.0;
        std::memcpy(&nanValue, mathFrame.vectors[0].data(), sizeof(nanValue));
        require(std::isnan(nanValue), "nan returns a quiet NaN");
    }
    {
        std::string sourceText = "hello world";
        std::string otherText = "hello world";
        std::vector<char> copyBuffer(32, '?');
        const uint64_t sourceAddress =
            reinterpret_cast<uint64_t>(sourceText.data());
        const uint64_t otherAddress =
            reinterpret_cast<uint64_t>(otherText.data());
        const uint64_t copyAddress = reinterpret_cast<uint64_t>(copyBuffer.data());
        std::vector<exec::AArch64GuestMemoryRegion> stringRegions{
            {sourceAddress, reinterpret_cast<uint8_t*>(sourceText.data()),
             sourceText.size() + 1,
             exec::GuestMemoryAccess::Read},
            {otherAddress, reinterpret_cast<uint8_t*>(otherText.data()),
             otherText.size() + 1,
             exec::GuestMemoryAccess::Read},
            {copyAddress, reinterpret_cast<uint8_t*>(copyBuffer.data()),
             copyBuffer.size(),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
        exec::AArch64GuestServiceCallFrame stringFrame;
        stringFrame.memory = stringRegions;

        const uint32_t indexService = bindService("_index");
        stringFrame.generalPurpose[0] = sourceAddress;
        stringFrame.generalPurpose[1] = 'w';
        require(static_cast<bool>(bridge.dispatch(indexService, stringFrame)) &&
                    stringFrame.generalPurpose[0] == sourceAddress + 6,
                "index returns the matching character pointer");
        const uint32_t bcmpService = bindService("_bcmp");
        stringFrame.generalPurpose = {};
        stringFrame.generalPurpose[0] = sourceAddress;
        stringFrame.generalPurpose[1] = otherAddress;
        stringFrame.generalPurpose[2] = sourceText.size();
        require(static_cast<bool>(bridge.dispatch(bcmpService, stringFrame)) &&
                    static_cast<int32_t>(stringFrame.generalPurpose[0]) == 0,
                "bcmp reports equal byte ranges");
        const uint32_t isxdigitService = bindService("_isxdigit");
        stringFrame.generalPurpose = {};
        stringFrame.generalPurpose[0] = 'F';
        require(static_cast<bool>(bridge.dispatch(isxdigitService, stringFrame)) &&
                    stringFrame.generalPurpose[0] != 0,
                "isxdigit accepts ASCII hex digits");

        std::string copySource = "abc";
        const uint64_t copySourceAddress =
            reinterpret_cast<uint64_t>(copySource.data());
        stringRegions.push_back(
            {copySourceAddress, reinterpret_cast<uint8_t*>(copySource.data()),
             copySource.size() + 1, exec::GuestMemoryAccess::Read});
        stringFrame.memory = stringRegions;
        const uint32_t stpcpyService = bindService("_stpcpy");
        stringFrame.generalPurpose = {};
        stringFrame.generalPurpose[0] = copyAddress;
        stringFrame.generalPurpose[1] = copySourceAddress;
        require(static_cast<bool>(bridge.dispatch(stpcpyService, stringFrame)) &&
                    stringFrame.generalPurpose[0] == copyAddress + 3 &&
                    std::strcmp(copyBuffer.data(), "abc") == 0,
                "stpcpy copies and returns the terminating NUL address");

        std::string padSource = "hi";
        const uint64_t padAddress =
            reinterpret_cast<uint64_t>(padSource.data());
        stringRegions.push_back(
            {padAddress, reinterpret_cast<uint8_t*>(padSource.data()),
             padSource.size() + 1, exec::GuestMemoryAccess::Read});
        stringFrame.memory = stringRegions;
        std::memset(copyBuffer.data(), '?', copyBuffer.size());
        const uint32_t stpncpyService = bindService("_stpncpy");
        stringFrame.generalPurpose = {};
        stringFrame.generalPurpose[0] = copyAddress;
        stringFrame.generalPurpose[1] = padAddress;
        stringFrame.generalPurpose[2] = 5;
        require(static_cast<bool>(bridge.dispatch(stpncpyService, stringFrame)) &&
                    stringFrame.generalPurpose[0] == copyAddress + 2 &&
                    copyBuffer[0] == 'h' && copyBuffer[1] == 'i' &&
                    copyBuffer[2] == 0 && copyBuffer[4] == 0,
                "stpncpy pads with NUL bytes through count");
    }
    {
        std::string number = "4294967295";
        const uint64_t numberAddress =
            reinterpret_cast<uint64_t>(number.data());
        std::array<uint64_t, 1> endSlot{0};
        const uint64_t endAddress = reinterpret_cast<uint64_t>(endSlot.data());
        exec::AArch64GuestServiceCallFrame parseFrame;
        std::array<exec::AArch64GuestMemoryRegion, 2> parseRegions{{
            {numberAddress, reinterpret_cast<uint8_t*>(number.data()),
             number.size() + 1, exec::GuestMemoryAccess::Read},
            {endAddress, reinterpret_cast<uint8_t*>(endSlot.data()),
             sizeof(endSlot),
             exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}}};
        parseFrame.memory = parseRegions;
        const uint32_t strtoulService = bindService("_strtoul_l");
        parseFrame.generalPurpose[0] = numberAddress;
        parseFrame.generalPurpose[1] = endAddress;
        parseFrame.generalPurpose[2] = 10;
        parseFrame.generalPurpose[3] = 0;
        require(static_cast<bool>(bridge.dispatch(strtoulService, parseFrame)) &&
                    parseFrame.generalPurpose[0] == 4294967295ULL &&
                    endSlot[0] == numberAddress + number.size(),
                "strtoul_l parses unsigned values and ignores the locale argument");
    }
    {
        const uint64_t allocated = invokeSurface(
            bindSurface("_malloc_type_zone_calloc"), {0, 4, 8, 0});
        require(allocated != 0, "malloc_type_zone_calloc allocates guest memory");
        const auto* bytes = reinterpret_cast<const uint8_t*>(
            static_cast<uintptr_t>(allocated));
        bool zeroed = true;
        for (size_t index = 0; index < 32; ++index) {
            if (bytes[index] != 0) { zeroed = false; break; }
        }
        require(zeroed, "malloc_type_zone_calloc zeroes the allocation");
    }
    require(invokeSurface(bindSurface("_dyld_get_active_platform"), {}) == 1,
            "dyld_get_active_platform reports PLATFORM_MACOS");
    require(invokeSurface(bindSurface("_dyld_has_inserted_or_interposing_libraries"), {}) == 0,
            "dyld has no inserted/interposing libraries");
    require(invokeSurface(bindSurface("_dyld_shared_cache_some_image_overridden"), {}) == 0,
            "dyld shared cache has no overridden images");
    require(invokeSurface(bindSurface("__dyld_is_memory_immutable"), {0, 1}) == 0,
            "relocated guest images are not reported as immutable shared cache memory");
    require(invokeSurface(bindSurface("_qos_class_main"), {}) == 0x15,
            "qos_class_main reports QOS_CLASS_DEFAULT");
    require(invokeSurface(bindSurface("_pthread_is_threaded_np"), {}) == 1,
            "pthread_is_threaded_np reports a multithreaded process");
    require(invokeSurface(bindSurface("_asl_new"), {0}) == 0,
            "asl_new fails closed with a NULL handle");
    require(invokeSurface(bindSurface("_sandbox_check_by_audit_token"),
                          {0, 0, 0}) == 0,
            "sandbox_check_by_audit_token allows operations when unsandboxed");

    const auto requireABI = [](std::string_view symbol,
                               exec::TranslatedBridgeValueClass result,
                               size_t argumentCount) {
        const auto abi = exec::darwinBridgeABIForSymbol(symbol);
        require(exec::validTranslatedBridgeABI(abi),
                "translated ABI entry is a valid contract");
        require(abi.callingConvention ==
                    exec::TranslatedBridgeCallingConvention::DarwinC,
                "translated ABI entry is a Darwin C contract");
        require(abi.result == result,
                "translated ABI result class matches the prototype");
        require(abi.argumentCount == argumentCount,
                "translated ABI argument count matches the prototype");
    };
    requireABI("_open", exec::TranslatedBridgeValueClass::GPR, 2);
    require(exec::darwinBridgeABIForSymbol("_open").variadic,
            "open is a variadic Darwin prototype");
    requireABI("_read", exec::TranslatedBridgeValueClass::GPR, 3);
    requireABI("_lseek", exec::TranslatedBridgeValueClass::GPR, 3);
    requireABI("_stat", exec::TranslatedBridgeValueClass::GPR, 2);
    requireABI("_lstat", exec::TranslatedBridgeValueClass::GPR, 2);
    requireABI("_fstat", exec::TranslatedBridgeValueClass::GPR, 2);
    requireABI("_opendir", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_readdir", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_closedir", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_getgid", exec::TranslatedBridgeValueClass::GPR, 0);
    requireABI("_seteuid", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_setegid", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_strerror", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_dup2", exec::TranslatedBridgeValueClass::GPR, 2);
    requireABI("_pipe", exec::TranslatedBridgeValueClass::GPR, 1);
    requireABI("_fork", exec::TranslatedBridgeValueClass::GPR, 0);
    requireABI("_execl", exec::TranslatedBridgeValueClass::GPR, 2);
    require(exec::darwinBridgeABIForSymbol("_execl").variadic,
            "execl is a variadic Darwin prototype");
    requireABI("_asl_vlog", exec::TranslatedBridgeValueClass::Void, 5);
    requireABI("_pthread_attr_set_qos_class_np",
               exec::TranslatedBridgeValueClass::GPR, 3);
    requireABI("_pthread_cond_timedwait",
               exec::TranslatedBridgeValueClass::GPR, 3);
    requireABI("_ceil", exec::TranslatedBridgeValueClass::FPR64, 1);
    requireABI("_scalbn", exec::TranslatedBridgeValueClass::FPR64, 2);
    requireABI("_stpcpy", exec::TranslatedBridgeValueClass::GPR, 2);
    requireABI("_strtoul_l", exec::TranslatedBridgeValueClass::GPR, 4);
    requireABI("__dyld_get_image_uuid",
               exec::TranslatedBridgeValueClass::GPR, 2);
    requireABI("_os_activity_create",
               exec::TranslatedBridgeValueClass::GPR, 4);

    for (const std::string_view symbol : {
             "_malloc", "_calloc", "_realloc", "_free", "_aligned_alloc",
             "_memcpy", "_memmove", "_memset", "_memcmp", "_memchr",
             "_bzero", "_strlen", "_strcmp", "_fflush", "_asin", "_atan2",
             "_cos", "_exp2", "_hypot", "_log10", "_pow", "_sin", "___assert_rtn",
             "_pthread_rwlock_rdlock", "_pthread_rwlock_wrlock",
             "_pthread_rwlock_unlock", "_pthread_mutex_destroy", "_snprintf"}) {
        handled = false;
        guestAddress = 0;
        status = runtime::bindWin32LibSystemProviderSymbol(
            symbol, bridge, state, guestAddress, handled);
        if (!(status && handled && guestAddress != 0)) {
            std::cerr << "failure: runtime-C primitive did not bind: " << symbol
                      << " status=" << status.message << " handled=" << handled << '\n';
            return 1;
        }
    }

    for (const auto* dataSymbol : {"___stdinp", "___stdoutp", "___stderrp"}) {
        handled = false; guestAddress = 0;
        status = runtime::bindWin32LibSystemProviderSymbol(
            dataSymbol, bridge, state, guestAddress, handled);
        require(status && handled && guestAddress != 0,
                "stdio data symbol binds as provider-owned storage");
    }
    guestAddress = 0;
    status = runtime::bindWin32LibSystemLazyTrap(
        "_mosaic_lazy_probe", bridge, guestAddress);
    require(status && guestAddress != 0, "lazy provider trap binds without a typed ABI");

    handled = true;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_mosaic_not_libsystem", bridge, state, guestAddress, handled);
    require(status && !handled && guestAddress == 0,
            "unknown libSystem symbols remain fail-closed");

    require(_putenv_s(kEnvironmentProbe,
                      hadOriginalEnvironment ? savedEnvironment.c_str() : "") == 0,
            "host environment probe is restored");
    std::cout << "Win32 libSystem provider contracts passed\n";
    return 0;
}
