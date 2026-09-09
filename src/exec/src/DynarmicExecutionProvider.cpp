#include <mosaic/exec/DynarmicExecutionProvider.h>

#include <mosaic/platform/Process.h>

#ifndef MOSAIC_ENABLE_ARM64_DBT
#define MOSAIC_ENABLE_ARM64_DBT 0
#endif

namespace mosaic::exec {

bool DynarmicExecutionProvider::isAvailable() {
#if MOSAIC_ENABLE_ARM64_DBT && (defined(_M_X64) || defined(__x86_64__))
    return true;
#else
    return false;
#endif
}

bool DynarmicExecutionProvider::prepare() {
    prepared_ = isAvailable();
    enabledPID_ = 0;
    return prepared_;
}

bool DynarmicExecutionProvider::enableForProcess(platform::ProcessId targetPID) {
    if (!prepared_) return false;
    const auto current = platform::currentProcessId();
    if (targetPID != 0 && targetPID != current) return false;
    enabledPID_ = current;
    return true;
}

JITCapabilities DynarmicExecutionProvider::capabilities() {
    JITCapabilities result;
    result.jitEnabled = prepared_ && enabledPID_ != 0;
    result.supportsPIDAttach = false;
    result.scriptedRegions = false;
    result.fileBackedExec = false;
    result.maxTranslatedCodeCacheBytes = 128ULL * 1024ULL * 1024ULL;
    return result;
}

}  // namespace mosaic::exec
