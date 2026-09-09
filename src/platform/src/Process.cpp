#include <mosaic/platform/Process.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace mosaic::platform {

ProcessId currentProcessId() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return getpid();
#endif
}

}  // namespace mosaic::platform
