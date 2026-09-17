// Mosaic — Win32 libSystem provider adapter contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32LibSystemProvider.h"
#include "windows/Win32PThreadPolicy.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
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
    loader.invokeGuest = [&](uint64_t function, uint64_t argument, size_t stackSize, uint64_t& result) {
        require(function == 0x44440000ULL, "pthread forwards the guest start routine");
        require(stackSize == 0, "pthread default attributes preserve the default guest stack request");
        require(std::this_thread::get_id() != contractThread, "pthread start routine runs on a host thread");
        pthreadInvoked.store(true, std::memory_order_release);
        result = argument ^ 0x55aa55aa55aa55aaULL;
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


    handled = true;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "__exit", bridge, state, guestAddress, handled);
    require(status && !handled && guestAddress == 0,
            "different __exit identity is not accidentally matched");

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
