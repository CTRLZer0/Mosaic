/*
 * Mosaic — Darwin translated bridge ABI catalog.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/DarwinBridgeABI.h>

#include <initializer_list>
#include <string_view>

namespace mosaic::exec {
namespace {

using Value = TranslatedBridgeValueClass;

std::string_view canonicalSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

bool symbolIsAny(std::string_view symbol,
                 std::initializer_list<std::string_view> candidates) {
    for (const auto candidate : candidates) {
        if (symbol == candidate) return true;
    }
    return false;
}

// objc_retain_xN / objc_release_xN take the object in xN and return it in x0.
// The catalog records the value classes; the executing bridge reads the
// numbered register explicitly.
bool isObjcRegisterVariant(std::string_view symbol, std::string_view prefix) {
    if (!symbol.starts_with(prefix)) return false;
    const auto suffix = symbol.substr(prefix.size());
    if (suffix.empty()) return false;
    for (const char ch : suffix) {
        if (ch < '0' || ch > '9') return false;
    }
    return true;
}

TranslatedBridgeABI cABI(Value result,
                         std::initializer_list<Value> arguments,
                         bool variadic = false) {
    TranslatedBridgeABI abi;
    if (arguments.size() > abi.arguments.size()) return abi;
    abi.callingConvention = TranslatedBridgeCallingConvention::DarwinC;
    abi.result = result;
    abi.argumentCount = static_cast<uint8_t>(arguments.size());
    abi.variadic = variadic;
    size_t index = 0;
    for (const auto argument : arguments) abi.arguments[index++] = argument;
    return abi;
}

TranslatedBridgeABI objcMessageABI() {
    TranslatedBridgeABI abi;
    abi.callingConvention =
        TranslatedBridgeCallingConvention::DarwinObjectiveCMessage;
    abi.result = Value::Dynamic;
    abi.argumentCount = 2;
    abi.arguments[0] = Value::GPR;
    abi.arguments[1] = Value::GPR;
    abi.runtimeSignature = true;
    return abi;
}

}  // namespace

TranslatedBridgeABI darwinBridgeABIForSymbol(std::string_view symbolName) {
    const auto symbol = canonicalSymbol(symbolName);

    // Objective-C message sends are intentionally modeled as runtime-signature
    // transitions. The selector-specific return/argument classes come from
    // Mosaic's Objective-C ABI catalog rather than a guessed universal prototype.
    if (symbolIsAny(symbol, {"objc_msgSend", "objc_msgSendSuper", "objc_msgSendSuper2"})) {
        return objcMessageABI();
    }

    if (symbol == "NSApplicationMain") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "NSTemporaryDirectory") return cABI(Value::GPR, {});
    if (symbol == "NSStringFromClass") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "NSRectFillUsingOperation") {
        // NSRect is a homogeneous aggregate of four CGFloat/double values on arm64
        // and is therefore carried in v0-v3; the compositing operation uses x0.
        return cABI(Value::Void, {Value::Aggregate, Value::GPR});
    }
    if (symbol == "DVTRunModalFirstLaunchRepair") {
        // IDEApplication calls it with no arguments and consumes the
        // DVTFirstLaunchRepairResult enum from x0.
        return cABI(Value::GPR, {});
    }

    if (symbolIsAny(symbol, {"TISCopyCurrentKeyboardInputSource",
                             "TISCopyInputMethodKeyboardLayoutOverride"})) {
        return cABI(Value::GPR, {});
    }
    if (symbol == "TISGetInputSourceProperty") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "KBGetLayoutType") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "LMGetKbdType") return cABI(Value::GPR, {});
    if (symbol == "UCKeyTranslate") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbol == "CGImageDestinationCreateWithData") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CGImageDestinationAddImage") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CGImageDestinationFinalize") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "CGImageSourceCreateWithData") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "CGImageSourceCreateImageAtIndex") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbol == "CFAbsoluteTimeGetCurrent") {
        return cABI(Value::FPR64, {});
    }

    if (symbolIsAny(symbol, {"ASI_BusSpeedInHz", "ASI_CPUSpeedInHz",
                             "ASI_NumberOfCPUs", "ASI_PhysicalMemorySize",
                             "ASI_CopyCurrentCPUDescription"})) {
        return cABI(Value::GPR, {});
    }
    if (symbol == "ASI_CopyComputerModelName" ||
        symbol == "ASI_CopyFormattedSerialNumber" ||
        symbol == "ASI_GetCurrentCPUDescriptionWithFormat") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "MTLCreateSystemDefaultDevice") return cABI(Value::GPR, {});
    if (symbol == "MTLCopyAllDevices") return cABI(Value::GPR, {});
    if (symbol == "MTLCopyAllDevicesWithObserver") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "MTLRemoveDeviceObserver") {
        return cABI(Value::Void, {Value::GPR});
    }

    if (symbol == "CGMainDisplayID") return cABI(Value::GPR, {});
    if (symbol == "CGDisplayPixelsWide" || symbol == "CGDisplayPixelsHigh")
        return cABI(Value::GPR, {Value::GPR});
    if (symbol == "CGDisplayScreenSize") return cABI(Value::Aggregate, {Value::GPR});

    if (symbol == "glGetString") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "glGetStringi") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "glGetIntegerv") return cABI(Value::Void, {Value::GPR, Value::GPR});
    if (symbol == "glGetError") return cABI(Value::GPR, {});

    if (symbolIsAny(symbol, {"CGLChoosePixelFormat", "CGLCreateContext"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"CGLDestroyContext", "CGLDestroyPixelFormat",
                             "CGLSetCurrentContext", "CGLErrorString"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "CGLGetCurrentContext") return cABI(Value::GPR, {});
    if (symbol == "CGLGetVirtualScreen") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "CGLSetOffScreen") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbol == "CFArrayCreate") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CFDictionaryCreateMutable") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CFDictionaryAddValue") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"CFDictionaryGetValue", "CFStringCompare"})) {
        return symbol == "CFDictionaryGetValue"
            ? cABI(Value::GPR, {Value::GPR, Value::GPR})
            : cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CFDictionaryGetTypeID") return cABI(Value::GPR, {});
    if (symbol == "CFNumberGetValue") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CFNetworkCopySystemProxySettings") return cABI(Value::GPR, {});
    if (symbol == "CFNetworkExecuteProxyAutoConfigurationURL") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "SCNetworkReachabilityCreateWithAddress") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "SCNetworkReachabilityCreateWithAddressPair") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "SCNetworkReachabilityGetFlags") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "SCNetworkReachabilitySetCallback") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "SCNetworkInterfaceCopyAll") {
        return cABI(Value::GPR, {});
    }
    if (symbol == "SCNetworkInterfaceGetBSDName" ||
        symbol == "SCNetworkInterfaceGetLocalizedDisplayName") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "SCNetworkReachabilitySetDispatchQueue") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }

    if (symbol == "CFBundleGetMainBundle") return cABI(Value::GPR, {});
    if (symbolIsAny(symbol, {"CFBundleGetIdentifier", "CFBundleCopyBuiltInPlugInsURL",
                             "CFBundleCopyBundleURL", "CFBundleCopyExecutableURL",
                             "CFBundleCopyResourcesDirectoryURL", "CFURLCopyAbsoluteURL",
                             "CFURLGetString"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "CFBundleCreate" || symbol == "CFURLCopyFileSystemPath") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "_CFBundleCreateUnique") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CFURLCreateWithString") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"CFURLCreateFromFileSystemRepresentation",
                             "CFURLCreateWithFileSystemPath",
                             "CFURLGetFileSystemRepresentation"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbol == "strlen") return cABI(Value::GPR, {Value::GPR});
    // POSIX time(2): time_t is a 64-bit long on Darwin arm64 and the argument
    // is an optional out-pointer.
    if (symbol == "time") return cABI(Value::GPR, {Value::GPR});
    if (symbolIsAny(symbol, {"strcmp", "strchr", "strrchr", "strstr", "strcpy",
                             "strcasestr", "strsep", "strcat"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"strncmp", "memcmp", "strncpy", "strncat", "strlcpy",
                             "strlcat"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "strdup") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "strndup") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "memcpy" || symbol == "memmove" || symbol == "memset" ||
        symbol == "memchr") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "bzero") return cABI(Value::Void, {Value::GPR, Value::GPR});

    if (symbol == "malloc") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "calloc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "aligned_alloc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "realloc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbolIsAny(symbol, {"malloc_size", "malloc_good_size"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "posix_memalign") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "free") return cABI(Value::Void, {Value::GPR});
    if (symbol == "abort") return cABI(Value::Void, {});
    if (symbol == "__assert_rtn") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "__stack_chk_fail") return cABI(Value::Void, {});
    if (symbol == "exit") return cABI(Value::Void, {Value::GPR});
    if (symbol == "abort_report_np") {
        return cABI(Value::Void, {Value::GPR}, true);
    }
    if (symbol == "fflush") return cABI(Value::GPR, {Value::GPR});
    if (symbolIsAny(symbol, {"fputc", "fputs"}))
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "vfprintf")
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    if (symbol == "snprintf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "fprintf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    }
    if (symbol == "fwrite") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "signal") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "setjmp" || symbol == "_setjmp") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "longjmp" || symbol == "_longjmp") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "sleep") return cABI(Value::GPR, {Value::GPR});

    if (symbolIsAny(symbol, {"getpid", "getppid", "getuid", "geteuid", "getgid",
                             "getegid", "arc4random", "mach_absolute_time",
                             "mach_continuous_time", "pthread_self", "dlerror",
                             "dispatch_get_main_queue", "dispatch_group_create",
                             "__error", "_NSGetArgc", "_NSGetArgv",
                             "_NSGetMachExecuteHeader",
                             "pthread_main_np", "issetugid", "qos_class_self"})) {
        return cABI(Value::GPR, {});
    }
    if (symbolIsAny(symbol, {"pthread_get_stackaddr_np",
                             "pthread_get_stacksize_np",
                             "pthread_getspecific"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"pthread_setspecific", "pthread_key_init_np"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "getaddrinfo") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "freeaddrinfo") return cABI(Value::Void, {Value::GPR});
    if (symbol == "getnameinfo") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                                Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "if_nametoindex") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "socket") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"close", "arc4random_uniform", "getenv", "unsetenv",
                             "pthread_mutex_lock", "pthread_mutex_unlock",
                             "pthread_getspecific", "pthread_key_delete", "dlclose",
                             "_dyld_get_image_name", "_dyld_get_image_header",
                             "_dyld_get_image_vmaddr_slide", "dispatch_semaphore_create",
                             "dispatch_semaphore_signal", "os_unfair_lock_trylock"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "read" || symbol == "write") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "open") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    }
    if (symbol == "lseek") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "mmap") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "munmap") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "mprotect") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "gettimeofday" || symbol == "clock_gettime" ||
        symbol == "clock_getres") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "nanosleep") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"strtol", "strtoll"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "strtold_l") {
        return cABI(Value::FPR64, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"strtol_l", "strtoul_l", "strtoimax_l"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "fopen") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "fclose") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "fread") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "fseek") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "ftell") return cABI(Value::GPR, {Value::GPR});
    if (symbolIsAny(symbol, {"rewind", "flockfile", "funlockfile"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "putc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "getline") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "stat") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "fstat" || symbol == "lstat") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"opendir", "readdir", "closedir",
                             "pipe", "seteuid", "setegid", "strerror",
                             "MDQueryGetResultCount"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    // `void globfree(glob_t *)`, `void MDQueryStop(MDQueryRef)` and the
    // MDQuery update-enable/disable calls return nothing; declaring a GPR
    // result would make the executor publish a value the callee never wrote.
    if (symbolIsAny(symbol, {"globfree", "MDQueryStop", "MDQueryEnableUpdates",
                             "MDQueryDisableUpdates"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"dup2", "MDItemCopyAttribute",
                             "MDItemCopyAttributes", "MDItemCopyAttributesBulk",
                             "MDQueryExecute", "MDQueryGetResultAtIndex"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "MDQueryGetAttributeValueOfResultAtIndex") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_attr_set_qos_class_np") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "glob" || symbol == "MDQueryCreate") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "asl_vlog") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "fork") return cABI(Value::GPR, {});
    if (symbol == "execl") return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    if (symbol == "posix_spawn") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR,
                                 Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "waitpid") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sigaction") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sigaltstack") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "asprintf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    }
    if (symbol == "vsnprintf") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "sscanf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    }
    if (symbol == "asl_log") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "setenv") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sysctl") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sysctlbyname") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "mach_timebase_info") return cABI(Value::GPR, {Value::GPR});

    if (symbolIsAny(symbol, {"dlopen", "dlsym"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"pthread_rwlock_rdlock", "pthread_rwlock_wrlock",
                             "pthread_rwlock_tryrdlock", "pthread_rwlock_trywrlock",
                             "pthread_rwlock_unlock", "pthread_rwlock_destroy"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "pthread_attr_setscope") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_atfork") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_setschedparam") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_kill") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"qos_class_main", "pthread_is_threaded_np",
                             "dyld_get_active_platform",
                             "malloc_default_purgeable_zone",
                             "_dyld_has_inserted_or_interposing_libraries",
                             "_dyld_shared_cache_some_image_overridden"})) {
        return cABI(Value::GPR, {});
    }
    if (symbolIsAny(symbol, {"kdebug_is_enabled", "os_retain", "isxdigit",
                             "NSVersionOfLinkTimeLibrary",
                             "NSVersionOfRunTimeLibrary",
                             "dyld_image_path_containing_address",
                             "_dyld_image_path_containing_address",
                             "_dyld_get_image_header_containing_address",
                             "_dyld_shared_cache_contains_path"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"index", "stpcpy", "getiopolicy_np",
                             "_dyld_is_memory_immutable"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "sys_dcache_flush") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"bcmp", "stpncpy", "__stpcpy_chk",
                             "setiopolicy_np", "malloc_zone_memalign"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "malloc_zone_batch_free") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"malloc_type_zone_calloc",
                             "malloc_type_zone_memalign",
                             "malloc_type_posix_memalign",
                             "malloc_zone_batch_malloc"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "difftime") {
        return cABI(Value::FPR64, {Value::GPR, Value::GPR});
    }
    if (symbol == "fegetround" || symbol == "getpwent") {
        return cABI(Value::GPR, {});
    }
    if (symbolIsAny(symbol, {"setpwent", "endpwent"})) {
        return cABI(Value::Void, {});
    }
    if (symbolIsAny(symbol, {"fesetround", "getgrnam", "getgrgid",
                             "inet_addr", "malloc_make_purgeable",
                             "malloc_make_nonpurgeable", "sandbox_note",
                             "sandbox_requests_integrity_protection_for_preference_domain"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "freehostent") return cABI(Value::Void, {Value::GPR});
    if (symbol == "malloc_zone_register") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"_dyld_get_image_uuid", "killpg", "mlock",
                             "munlock", "malloc_zone_claimed_address"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "getipnodebyname") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "mknod") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "NXFindBestFatArch") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_cond_timedwait_relative_np") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sandbox_check_by_audit_token") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sandbox_extension_release_file") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "sandbox_extension_issue_file_to_self") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sandbox_extension_issue_related_file_to_process") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "sandbox_free_error") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "sandbox_init_with_parameters") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "asl_new") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "asl_open") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "asl_set") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "asl_send") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"asl_close", "asl_free"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "os_activity_create" || symbol == "_os_activity_create") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "os_activity_scope_enter" ||
        symbol == "_os_activity_scope_enter") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "os_activity_scope_leave" ||
        symbol == "_os_activity_scope_leave") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"OSSpinLockLock", "OSSpinLockUnlock"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "pthread_rwlock_init") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "dladdr") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "_tlv_bootstrap") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "_dyld_find_unwind_sections") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "_dyld_register_func_for_remove_image") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "pthread_cond_broadcast") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "pthread_cond_wait") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "pthread_cond_timedwait") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_mach_thread_np") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "pthread_getname_np") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_dyld_image_count") return cABI(Value::GPR, {});

    if (symbolIsAny(symbol, {"pthread_setspecific", "pthread_key_create", "pthread_once",
                             "pthread_join"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_create") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_detach" || symbol == "pthread_attr_init" ||
        symbol == "pthread_attr_destroy") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "pthread_attr_setdetachstate" ||
        symbol == "pthread_attr_setstacksize" ||
        symbol == "pthread_attr_setinheritsched" ||
        symbol == "pthread_attr_setschedpolicy" ||
        symbol == "pthread_attr_setschedparam") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }

    if (symbolIsAny(symbol, {"dispatch_async", "dispatch_sync", "dispatch_once",
                             "dispatch_barrier_async", "dispatch_barrier_sync"})) {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"dispatch_async_f", "dispatch_sync_f", "dispatch_once_f",
                             "dispatch_barrier_async_f", "dispatch_barrier_sync_f",
                             "dispatch_group_async", "dispatch_group_notify"})) {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"dispatch_get_global_queue", "dispatch_time",
                             "dispatch_walltime", "dispatch_semaphore_wait",
                             "dispatch_group_wait"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "dispatch_get_main_queue") {
        return cABI(Value::GPR, {});
    }
    if (symbol == "dispatch_queue_create") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "dispatch_group_create") {
        return cABI(Value::GPR, {});
    }
    if (symbolIsAny(symbol, {"dispatch_group_enter", "dispatch_group_leave",
                             "dispatch_suspend", "dispatch_resume",
                             "dispatch_release", "dispatch_retain"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    // Darwin exports the implementation entry points with a leading underscore
    // (`_os_log_impl`), so the Mach-O import is `__os_log_impl`. Normalize one
    // more underscore before matching the C names.
    const auto osSymbol = symbol.starts_with('_') ? symbol.substr(1) : symbol;
    if (symbolIsAny(osSymbol, {"os_log_create", "os_log_type_enabled"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(osSymbol, {"os_log_impl", "os_log_debug_impl", "os_log_error_impl",
                               "os_log_fault_impl", "os_log_default"}) ||
        (osSymbol.starts_with("os_log_") && osSymbol.ends_with("_impl"))) {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR});
    }
    if (symbolIsAny(osSymbol, {"os_variant_has_internal_content",
                               "os_variant_is_darwinos"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "xpc_connection_create") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "xpc_connection_create_mach_service") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "xpc_connection_send_message_with_reply") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"xpc_connection_set_event_handler",
                             "xpc_connection_send_message",
                             "xpc_dictionary_get_string",
                             "xpc_dictionary_get_bool",
                             "xpc_dictionary_get_int64",
                             "xpc_dictionary_get_uint64"})) {
        return cABI(symbol.starts_with("xpc_dictionary_get") ? Value::GPR
                                                             : Value::Void,
                    {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"xpc_connection_resume", "xpc_connection_cancel",
                             "xpc_connection_suspend", "xpc_release"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "xpc_retain" || symbol == "xpc_get_type") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "xpc_dictionary_create") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "xpc_dictionary_set_string") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "xpc_dictionary_set_data") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "confstr") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "chmod") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "dprintf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR}, true);
    }
    if (symbol == "getuid") {
        return cABI(Value::GPR, {});
    }
    if (symbol == "isatty") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "syslog$DARWIN_EXTSN" || symbol == "syslog") {
        return cABI(Value::Void, {Value::GPR}, true);
    }
    if (symbol == "_exit" || symbol == "_Unwind_Resume") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "res_9_dn_expand") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR,
                                Value::GPR, Value::GPR});
    }
    if (symbol == "res_9_ninit") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "res_9_nclose") return cABI(Value::Void, {Value::GPR});
    if (symbol == "res_9_nmkquery") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                                Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                                Value::GPR, Value::GPR});
    }
    if (symbol == "res_9_nsend") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR,
                                Value::GPR, Value::GPR});
    }
    if (symbol == "res_9_setservers") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbol == "SecItemCopyMatching") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }

    if (symbolIsAny(symbol, {"SecRequirementCreateWithString", "SecStaticCodeCreateWithPath"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "SecStaticCodeCheckValidityWithErrors") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    // Authorization Services (Authorization.h): every parameter is a pointer,
    // a flags word, or an out-pointer, and OSStatus is a 32-bit int return.
    if (symbolIsAny(symbol, {"AuthorizationCreate", "AuthorizationCopyRights"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "AuthorizationRightSet") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR});
    }
    if (symbolIsAny(symbol, {"AuthorizationFree", "AuthorizationMakeExternalForm",
                             "AuthorizationRightGet"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }

    if (symbolIsAny(symbol, {"asin", "cos", "exp", "exp2", "log", "log10",
                             "log2", "sin", "atan", "acos", "__exp10",
                             "acosh", "asinh", "atanh", "cosh", "sinh",
                             "tanh", "sqrt", "trunc", "erf", "erfc",
                             "expm1", "log1p", "logb", "lgamma",
                             "tgamma"})) {
        return cABI(Value::FPR64, {Value::FPR64});
    }
    if (symbolIsAny(symbol, {"atan2", "fmod", "hypot", "pow", "remainder",
                             "copysign", "fdim", "nextafter"})) {
        return cABI(Value::FPR64, {Value::FPR64, Value::FPR64});
    }
    if (symbolIsAny(symbol, {"cosf", "exp2f", "expf", "log10f", "log2f",
                             "logf", "sinf", "acosf", "acoshf", "asinf",
                             "asinhf", "atanf", "atanhf", "cbrtf", "coshf",
                             "erfcf", "erff", "expm1f", "log1pf", "logbf",
                             "sinhf", "tanf", "tanhf", "tgammaf"})) {
        return cABI(Value::FPR32, {Value::FPR32});
    }
    if (symbolIsAny(symbol, {"fmodf", "remainderf", "atan2f", "copysignf",
                             "fdimf", "hypotf", "nextafterf", "powf"})) {
        return cABI(Value::FPR32, {Value::FPR32, Value::FPR32});
    }
    if (symbol == "jn" || symbol == "yn") {
        return cABI(Value::FPR64, {Value::GPR, Value::FPR64});
    }
    if (symbol == "lgamma_r") {
        return cABI(Value::FPR64, {Value::FPR64, Value::GPR});
    }
    if (symbol == "lgammaf_r") {
        return cABI(Value::FPR32, {Value::FPR32, Value::GPR});
    }
    if (symbol == "remquo") {
        return cABI(Value::FPR64, {Value::FPR64, Value::FPR64, Value::GPR});
    }
    if (symbol == "remquof") {
        return cABI(Value::FPR32, {Value::FPR32, Value::FPR32, Value::GPR});
    }
    if (symbol == "modf") {
        return cABI(Value::FPR64, {Value::FPR64, Value::GPR});
    }
    if (symbol == "nanf") {
        return cABI(Value::FPR32, {Value::GPR});
    }
    if (symbol == "__sincos_stret") {
        // struct { double sin; double cos; } is returned as an HFA in v0/v1.
        return cABI(Value::Aggregate, {Value::FPR64});
    }
    if (symbol == "__sincosf_stret") {
        return cABI(Value::Aggregate, {Value::FPR32});
    }
    if (symbol.starts_with("_simd_")) {
        if (!symbol.ends_with("_d2") && !symbol.ends_with("_f4"))
            return cABI(Value::Vector128, {Value::Vector128});
        std::string_view base = symbol.substr(6);
        base.remove_suffix(3);
        if (base == "sincos" || base == "sincospi") {
            return cABI(Value::Void,
                        {Value::Vector128, Value::GPR, Value::GPR});
        }
        if (symbolIsAny(base, {"atan2", "fmod", "hypot", "nextafter",
                               "pow", "remainder"})) {
            return cABI(Value::Vector128,
                        {Value::Vector128, Value::Vector128});
        }
        return cABI(Value::Vector128, {Value::Vector128});
    }
    if (symbol.starts_with("__invert_")) {
        const auto rest = symbol.substr(9);
        if (rest == "d3" || rest == "d4") {
            return cABI(Value::Aggregate, {Value::GPR});
        }
        return cABI(Value::Aggregate, {Value::Aggregate});
    }
    if (symbol == "cbrt" || symbol == "sqrt" || symbol == "trunc")
        return cABI(Value::FPR64, {Value::FPR64});
    if (symbol == "atof") return cABI(Value::FPR64, {Value::GPR});
    if (symbol == "gmtime") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "frexp" || symbol == "ldexp" || symbol == "scalbn") {
        return cABI(Value::FPR64, {Value::FPR64, Value::GPR});
    }
    if (symbolIsAny(symbol, {"scalbnf", "frexpf", "ldexpf"})) {
        return cABI(Value::FPR32, {Value::FPR32, Value::GPR});
    }
    if (symbolIsAny(symbol, {"ceil", "floor", "j0", "j1", "y0", "y1"})) {
        return cABI(Value::FPR64, {Value::FPR64});
    }
    if (symbol == "nan") {
        return cABI(Value::FPR64, {Value::GPR});
    }
    if (symbol == "feclearexcept" || symbol == "fetestexcept" ||
        symbol == "getpriority" || symbol == "imaxabs") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "getentropy" || symbol == "setsid" ||
        symbol == "pthread_condattr_init" ||
        symbol == "pthread_set_qos_class_self_np") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "wait4" || symbol == "futimens") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"_tlv_atexit", "kdebug_trace_string",
                             "strptime", "res_9_getservers",
                             "res_9_ndestroy",
                             "pthread_getschedparam"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "atoll") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "dirname_r") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"fsctl", "mincore", "utime",
                             "guarded_open_np", "guarded_close_np"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR});
    }
    if (symbol.starts_with("_dispatch_is_")) {
        return cABI(Value::GPR, {});
    }
    if (symbol == "os_unfair_recursive_lock_trylock") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"malloc_create_zone", "malloc_type_zone_malloc",
                             "malloc_type_zone_realloc", "malloc_zone_free"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "vm_purgable_control") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "__exp10f") return cABI(Value::FPR32, {Value::FPR32});
    if (symbol == "div") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }

    if (symbol == "UACursorGetScale") return cABI(Value::FPR64, {});
    if (symbol == "CACornerRadiiEqualToRadii") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "CAFrameRateRangeIsEqualToRange") {
        return cABI(Value::GPR,
                    {Value::FPR32, Value::FPR32, Value::FPR32,
                     Value::FPR32, Value::FPR32, Value::FPR32});
    }

    if (symbol == "FSEventStreamCreate") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                                Value::GPR, Value::FPR64, Value::GPR});
    }
    if (symbolIsAny(symbol, {"FSEventStreamStart", "FSEventStreamGetLatestEventId"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"FSEventStreamStop", "FSEventStreamInvalidate",
                             "FSEventStreamRelease", "FSEventStreamFlushSync"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "FSEventStreamSetDispatchQueue") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "FSEventsGetCurrentEventId") return cABI(Value::GPR, {});
    if (symbol == "LSCopyDefaultApplicationURLForURL") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"_LSCopyApplicationInformation",
                             "_LSCopyMatchingApplicationsWithItems"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {
            "UTTypeConformsTo", "UTTypeCopyPreferredTagWithClass",
            "CSBackupIsItemExcluded",
            "LSCopyApplicationURLsForBundleIdentifier",
            "LSCopyApplicationURLsForURL", "LSOpenCFURLRef",
            "LSOpenFromURLSpec"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"UTTypeIsDeclared", "UTTypeIsDynamic",
                             "UTTypeCopyDescription",
                             "UTTypeCopyParentIdentifiers",
                             "UTTypeCopyDeclaration", "UTCreateStringForOSType",
                             "FSEventStreamCopyPathsBeingWatched",
                             "BKSWatchdogAssertionCreateForPID"})) {
        return symbol == "BKSWatchdogAssertionCreateForPID"
            ? cABI(Value::GPR, {Value::GPR, Value::GPR})
            : cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "UTTypeCreatePreferredIdentifierForTag" ||
        symbol == "LSCopyDefaultApplicationURLForContentType" ||
        symbol == "CSBackupSetItemExcluded" ||
        symbol == "DASessionScheduleWithRunLoop" ||
        symbol == "DASessionUnscheduleFromRunLoop") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "DASessionCreate" || symbol == "DICopyStrError" ||
        symbol == "AnalyticsSendEventLazy" ||
        symbol == "_LSGetCurrentApplicationASN" ||
        symbol == "_LSCopyRunningApplicationArray" ||
        symbol == "_LSCopyFrontApplication") {
        return cABI(Value::GPR, symbol == "_LSGetCurrentApplicationASN" ||
                                         symbol == "_LSCopyRunningApplicationArray" ||
                                         symbol == "_LSCopyFrontApplication"
                                     ? std::initializer_list<Value>{}
                                     : std::initializer_list<Value>{Value::GPR});
    }
    if (symbol == "DIHLDiskImageAttach") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"LSOpenURLsWithRole",
                             "_LSOpenURLsWithCompletionHandler",
                             "_LSRegisterURLWithOptions",
                             "_LSSetApplicationInformationItem",
                             "_LSCopyApplicationInformationItem",
                             "_LSCopyMetaApplicationInformationItem"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "CFNetworkCopyProxiesForURL") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "CFHTTPMessageSetHeaderFieldValue") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {
            "_CFHTTPServerConnectionSetClient",
            "_CFHTTPServerConnectionSetDispatchQueue",
            "_CFHTTPServerCreateWithAcceptedSocket",
            "_CFHTTPServerInvalidate",
            "_CFHTTPServerRequestCopyProperty",
            "_CFHTTPServerRequestCreateResponseMessage",
            "_CFHTTPServerResponseCreateWithBodyStream",
            "_CFHTTPServerResponseCreateWithData",
            "_CFHTTPServerResponseEnqueue",
            "_CFHTTPServerSetDispatchQueue",
            "_CFHTTPServerSetProperty"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    if (symbolIsAny(symbol, {"os_unfair_lock_lock", "os_unfair_lock_unlock"})) {
        return cABI(Value::Void, {Value::GPR});
    }

    if (symbol == "objc_getProperty") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "objc_setProperty_atomic_copy") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"objc_retain", "objc_autorelease", "objc_retainBlock",
                             "objc_retainAutorelease", "objc_autoreleaseReturnValue",
                             "objc_retainAutoreleaseReturnValue",
                             "objc_retainAutoreleasedReturnValue",
                             "objc_claimAutoreleasedReturnValue",
                             "objc_unsafeClaimAutoreleasedReturnValue", "objc_opt_class"}) ||
        isObjcRegisterVariant(symbol, "objc_retain_x")) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"objc_release", "objc_destroyWeak", "objc_autoreleasePoolPop",
                             "_objc_autoreleasePoolPop",
                             "objc_registerClassPair", "objc_disposeClassPair",
                             "objc_enumerationMutation", "_Block_release"}) ||
        isObjcRegisterVariant(symbol, "objc_release_x")) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "_objc_autoreleasePoolPush") {
        return cABI(Value::GPR, {});
    }
    if (symbol == "_objc_beginClassEnumeration") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_objc_enumerateNextClass") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "_objc_endClassEnumeration") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"objc_storeWeak", "objc_initWeak"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "objc_storeStrong") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "objc_loadWeakRetained" || symbol == "_Block_copy") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "objc_autoreleasePoolPush") return cABI(Value::GPR, {});
    if (symbol == "objc_alloc" || symbol == "objc_alloc_init" ||
        symbol == "objc_allocWithZone" || symbol == "objc_opt_new" ||
        symbol == "objc_opt_self") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "objc_opt_isKindOfClass") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "objc_setProperty_nonatomic_copy") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_objc_personality_v0") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_Block_object_assign") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_Block_object_dispose") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }

    if (symbolIsAny(symbol, {"sel_registerName", "sel_getName", "objc_getClass",
                             "objc_lookUpClass", "objc_getMetaClass", "class_getName",
                             "class_getSuperclass", "object_getClass", "object_getClassName",
                             "method_getImplementation", "method_getTypeEncoding"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"sel_isEqual", "class_getInstanceMethod"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "objc_allocateClassPair") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "class_addMethod") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "objc_setAssociatedObject") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    // libobjc introspection surface imported directly by the Swift runtime.
    if (symbolIsAny(symbol, {"class_getInstanceSize", "class_isMetaClass",
                             "ivar_getOffset", "objc_retainBlock",
                             "protocol_getName", "_objc_rootAutorelease"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"class_conformsToProtocol", "class_copyIvarList",
                             "class_createInstance", "class_getClassMethod",
                             "class_getMethodImplementation",
                             "class_respondsToSelector", "class_setSuperclass",
                             "class_addProtocol", "objc_getAssociatedObject",
                             "objc_getProtocol", "objc_initWeak",
                             "objc_lookUpClass", "object_setClass",
                             "protocol_conformsToProtocol", "objc_constructInstance",
                             "objc_readClassPair"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"objc_copyWeak", "objc_moveWeak",
                             "_objc_realizeClassFromSwift",
                             "objc_setHook_getClass", "objc_setHook_getImageName",
                             "objc_setHook_lazyClassNamer"})) {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "objc_destructInstance" || symbol == "objc_addLoadImageFunc") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "objc_sync_enter" || symbol == "objc_sync_exit" ||
        symbol == "object_dispose") {
        return cABI(Value::GPR, {Value::GPR});
    }

    // libc++ runtime surface imported by the Swift runtime. String members
    // return `this`; the two by-value returns use the AAPCS64 x8 hidden
    // result pointer (the handler writes it and returns it in x0).
    if (symbol == "_ZNSt3__112__next_primeEm") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "_ZNSt3__16thread20hardware_concurrencyEv") {
        return cABI(Value::GPR, {});
    }
    if (symbolIsAny(symbol, {
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_",
        })) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE5eraseEmm",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6resizeEmc",
            "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm",
        })) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol ==
        "_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKcm") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"_ZNSt3__19to_stringEi", "_ZNSt3__19to_stringEj",
                             "_ZNSt3__19to_stringEl", "_ZNSt3__19to_stringEm",
                             "_ZNSt3__19to_stringEx", "_ZNSt3__19to_stringEy"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol ==
        "_ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "_Znwm" || symbol == "__cxa_guard_acquire") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "_ZnwmSt11align_val_t") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "_ZdlPvm") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "_ZdlPvmSt11align_val_t") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_ZdlPv" || symbol == "_ZdaPv") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "__cxa_guard_release" || symbol == "__cxa_guard_abort") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "__cxa_pure_virtual") {
        return cABI(Value::Void, {});
    }
    if (symbol == "__cxa_demangle") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "__gxx_personality_v0") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR},
                    true);
    }

    // libc++abi RTTI, exception and refcount entry points imported by dynamically
    // loaded frameworks (DebugSymbolsDT and its dependents). These follow the
    // Itanium C++ ABI: `this`/exception pointers are ordinary GPR arguments.
    if (symbolIsAny(symbol, {
            "_ZNSt9exceptionD0Ev", "_ZNSt9exceptionD1Ev", "_ZNSt9exceptionD2Ev",
            "_ZNSt12length_errorD1Ev", "_ZNSt12length_errorD2Ev",
            "_ZNSt20bad_array_new_lengthC1Ev", "_ZNSt20bad_array_new_lengthC2Ev",
            "_ZNSt20bad_array_new_lengthD1Ev", "_ZNSt20bad_array_new_lengthD2Ev",
            "_ZNSt3__119__shared_weak_countD2Ev",
            "_ZNSt3__119__shared_weak_count14__release_weakEv",
            "__cxa_free_exception",
        })) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"__cxa_begin_catch",
                             "__cxa_get_exception_ptr"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"__cxa_rethrow", "__cxa_end_catch",
                             "_ZSt9terminatev",
                             "__cxa_throw_bad_array_new_length",
                             "__cxa_deleted_virtual"})) {
        return cABI(Value::Void, {});
    }
    if (symbol == "_ZNSt11logic_errorC2EPKc") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "_ZNKSt9exception4whatEv") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "_ZNKSt3__119__shared_weak_count13__get_deleterERKSt9type_info") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "__cxa_allocate_exception") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "__cxa_throw") {
        return cABI(Value::Void,
                    {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"__cxa_current_exception_type",
                             "__cxa_bad_cast", "__cxa_bad_typeid"})) {
        return cABI(Value::GPR, {});
    }
    if (symbolIsAny(symbol, {"__cxa_call_unexpected",
                             "__cxa_call_terminate"})) {
        return cABI(Value::Void, {Value::GPR});
    }

    // libc++ synchronisation primitives imported by the Swift Foundation
    // overlay. mutex/condition_variable objects are opaque guest storage; the
    // provider maps each address to a host primitive.
    if (symbolIsAny(symbol, {"_ZNSt3__15mutex4lockEv",
                             "_ZNSt3__15mutex6unlockEv",
                             "_ZNSt3__15mutexD1Ev",
                             "_ZNSt3__118condition_variableD1Ev",
                             "_ZNSt3__118condition_variable10notify_allEv"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "_ZNSt3__118condition_variable4waitERNS_11unique_lockINS_5mutexEEE") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "_ZNSt3__111__call_onceERVmPvPFvS2_E") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "__dynamic_cast") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    // libc++ support surface from Darwin libSystem: ctype/wide-char
    // extensions, stdio/POSIX additions and Itanium unwinder entry points.
    if (symbolIsAny(symbol, {"__tolower", "__toupper", "___tolower_l",
                             "___toupper_l", "arc4random"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"__maskrune", "__maskrune_l"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"__ulock_wait", "__ulock_wake"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_Unwind_RaiseException") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "_Unwind_DeleteException") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "_Unwind_SetGR") {
        return cABI(Value::Void, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "_Unwind_SetIP") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"_Unwind_GetIP", "_Unwind_GetLanguageSpecificData",
                             "_Unwind_GetRegionStart"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "asprintf_l") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "vasprintf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "catopen") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "catgets") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"catclose", "copyfile_state_free", "fdopendir",
                             "ftello", "getc", "getwc", "pthread_cond_destroy",
                             "pthread_cond_signal", "pthread_cond_broadcast",
                             "pthread_mutexattr_destroy", "pthread_mutexattr_init",
                             "remove"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "copyfile_state_alloc") {
        return cABI(Value::GPR, {});
    }
    if (symbol == "fchmodat") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "fputwc") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "fseeko") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "ftruncate") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "malloc_type_aligned_alloc") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "mbrlen_l") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_mutexattr_settype") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "setbuf") return cABI(Value::Void, {Value::GPR, Value::GPR});
    if (symbol == "snprintf_l") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "sscanf_l") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "statvfs") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbol == "strerror_r") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "strftime_l") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "strtof") {
        return cABI(Value::FPR32, {Value::GPR, Value::GPR});
    }
    if (symbol == "strtold") {
        return cABI(Value::FPR64, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"strtoll_l", "strtoull", "strtoull_l"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "swprintf") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR}, true);
    }
    if (symbol == "truncate") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbolIsAny(symbol, {"ungetc", "ungetwc"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "utimensat") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "wcscoll_l") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "wcsnrtombs_l") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"wcstod", "wcstold"})) {
        return cABI(Value::FPR64, {Value::GPR, Value::GPR});
    }
    if (symbol == "wcstof") {
        return cABI(Value::FPR32, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"wcstol", "wcstoll", "wcstoul", "wcstoull"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "wcsxfrm_l") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "wctob_l") return cABI(Value::GPR, {Value::GPR, Value::GPR});
    if (symbolIsAny(symbol, {"wmemchr", "wmemcmp"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }

    // IOKit surface consumed during Xcode startup (CoreSymbolicationDT,
    // hardware/power queries).
    if (symbol == "OSKextCopyLoadedKextInfo") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"IOServiceGetMatchingServices",
                             "IORegistryEntryGetChildIterator",
                             "IORegistryEntryGetParentEntry",
                             "IORegistryEntryGetNameInPlane",
                             "IOPMAssertionDeclareUserActivity"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"IORegistryEntryCreateCFProperties",
                             "IORegistryEntryCreateCFProperty", "IOServiceOpen",
                             "IOPMAssertionCreateWithName",
                             "IORegistryEntryGetLocationInPlane"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "IOConnectCallStructMethod") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR});
    }
    if (symbol == "IOConnectCallScalarMethod") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"IORegistryEntryGetName",
                             "IORegistryEntryGetRegistryEntryID",
                             "IORegistryEntryFromPath", "IOServiceGetMatchingService",
                             "IOObjectGetClass", "_IOObjectGetClass", "IOMasterPort",
                             "IOPSGetPowerSourceDescription"})) {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"IOIteratorNext", "IOServiceMatching",
                             "IOServiceNameMatching", "IORegistryEntryIDMatching",
                             "IORegistryGetRootEntry", "IOObjectRelease",
                             "IOServiceClose", "IOPMAssertionRelease",
                             "IOPSCopyPowerSourcesList"})) {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"IOPSGetPowerSourcesInfo",
                             "IOPSCopyPowerSourcesInfo"})) {
        return cABI(Value::GPR, {});
    }
    if (symbol == "IOPSGetTimeRemainingEstimate") {
        return cABI(Value::FPR64, {});
    }

    // CoreSymbolicationDT libSystem surface: libc additions, dyld shared-cache
    // introspection and Mach/task process queries.
    if (symbol == "objc_exception_throw") {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbol == "printf") return cABI(Value::GPR, {Value::GPR}, true);
    if (symbolIsAny(symbol, {"puts", "getprogname", "mach_error_string",
                             "mach_host_self", "sandbox_check",
                             "_dyld_get_shared_cache_range",
                             "_dyld_get_shared_cache_uuid",
                             "_dyld_shared_cache_real_path",
                             "dyld_shared_cache_file_path",
                             "_dyld_process_info_create",
                             "_dyld_process_info_notify_main",
                             "dyld_process_create_for_task",
                             "dyld_process_snapshot_create_for_process"})) {
        if (symbol == "puts") return cABI(Value::GPR, {Value::GPR});
        if (symbol == "getprogname" || symbol == "mach_host_self" ||
            symbol == "_dyld_shared_cache_real_path" ||
            symbol == "dyld_shared_cache_file_path") {
            return cABI(Value::GPR, {});
        }
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"putchar", "madvise", "pthread_setname_np",
                             "dyld_process_dispose", "dyld_process_snapshot_dispose",
                             "_dyld_process_info_release",
                             "_dyld_process_info_notify_release",
                             "dyld_shared_cache_get_base_address",
                             "dyld_shared_cache_get_mapped_size",
                             "dyld_shared_cache_is_mapped_private",
                             "dyld_is_simulator_platform"})) {
        if (symbol == "madvise") {
            return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
        }
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbol == "strcasecmp") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "strpbrk") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "strnstr") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "strlcat") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "unlink") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "dup") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "pread") {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbol == "getwd") return cABI(Value::GPR, {Value::GPR});
    if (symbol == "uuid_unparse") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_cond_init") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "pthread_threadid_np") {
        return cABI(Value::GPR, {Value::GPR, Value::GPR});
    }
    if (symbol == "mach_error") {
        return cABI(Value::Void, {Value::GPR, Value::GPR});
    }
    if (symbol == "mach_task_is_self" || symbol == "pid_for_task") {
        return cABI(Value::GPR, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"_os_crash", "_os_assert_log"})) {
        return cABI(Value::Void, {Value::GPR});
    }
    if (symbolIsAny(symbol, {"mach_msg_send", "mach_port_allocate",
                             "mach_vm_allocate", "mach_vm_deallocate",
                             "mach_vm_read_overwrite", "mach_vm_remap_new",
                             "thread_get_state", "task_info",
                             "task_map_corpse_info_64", "task_read_for_pid",
                             "task_resume", "task_resume2", "task_suspend2",
                             "proc_pidinfo", "proc_pidpath", "proc_name",
                             "vm_map_page_query"})) {
        if (symbol == "mach_vm_allocate" || symbol == "mach_vm_deallocate" ||
            symbol == "mach_vm_read_overwrite") {
            return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
        }
        return cABI(Value::GPR, {Value::GPR, Value::GPR, Value::GPR});
    }
    if (symbolIsAny(symbol, {"mach_msg_server_once", "mach_port_get_context",
                             "mach_port_insert_right", "mach_port_mod_refs",
                             "mach_port_set_context", "mach_vm_protect",
                             "mach_vm_region_recurse", "thread_set_exception_ports",
                             "task_set_exception_ports", "host_info", "kas_info"})) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR,
                     Value::GPR, Value::GPR});
    }
    if (symbol.starts_with("_dyld_") || symbol.starts_with("dyld_")) {
        return cABI(Value::GPR,
                    {Value::GPR, Value::GPR, Value::GPR, Value::GPR, Value::GPR});
    }

    return {};
}

}  // namespace mosaic::exec
