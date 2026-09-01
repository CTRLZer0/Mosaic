#include <mosaic/exec/ScriptedRegions.h>

#if defined(__APPLE__)
#include <unistd.h>

extern "C" {
int csops(pid_t pid, unsigned int ops, void* useraddr, size_t usersize);
}
#endif

#if defined(__aarch64__)
__attribute__((noinline, optnone, naked))
void JIT26Detach(void) {
    __asm__(
        "mov x16, #0\n"
        "brk #0xf00d\n"
        "ret\n");
}

__attribute__((noinline, optnone, naked))
void* JIT26PrepareRegion(void* address, size_t length) {
    __asm__(
        "mov x16, #1\n"
        "brk #0xf00d\n"
        "ret\n");
}
#endif

namespace mosaic::exec {

namespace {

bool g_active = false;

#if defined(__APPLE__)
constexpr uint32_t kCsOpsStatus = 0;
constexpr uint32_t kCsDebugged = 0x10000000;

bool debuggerAttachedToProcess() {
    uint32_t flags = 0;
    if (csops(getpid(), kCsOpsStatus, &flags, sizeof(flags)) != 0) {
        return false;
    }
    return (flags & kCsDebugged) != 0;
}
#else
bool debuggerAttachedToProcess() {
    return false;
}
#endif

}  // namespace

void setScriptedRegionsActive(bool active) {
    g_active = active;
}

bool scriptedRegionsActive() {
    return g_active;
}

bool debuggerAttached() {
    return debuggerAttachedToProcess();
}

bool prepareScriptedRegion(void* address, size_t length) {
    if (!g_active || !debuggerAttachedToProcess()) {
        return false;
    }
#if defined(__aarch64__)
    void* prepared = JIT26PrepareRegion(address, length);
    return prepared != nullptr;
#else
    (void)address;
    (void)length;
    return false;
#endif
}

void detachScriptedRegions() {
    if (!g_active) {
        return;
    }
    g_active = false;
#if defined(__aarch64__)
    if (debuggerAttachedToProcess()) {
        JIT26Detach();
    }
#endif
}

}  // namespace mosaic::exec
