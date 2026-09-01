#include <mosaic/jit/Entitlements.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>

extern "C" {
void* SecTaskCreateFromSelf(CFAllocatorRef allocator);
CFTypeRef SecTaskCopyValueForEntitlement(void* task, CFStringRef entitlement, CFErrorRef* error);
}
#endif

namespace mosaic::jit {

bool hostHasGetTaskAllow() {
#if defined(__APPLE__)
    void* task = SecTaskCreateFromSelf(nullptr);
    if (!task) {
        return false;
    }
    CFTypeRef value = SecTaskCopyValueForEntitlement(task, CFSTR("get-task-allow"), nullptr);
    const bool result = value && CFEqual(value, kCFBooleanTrue);
    if (value) {
        CFRelease(value);
    }
    CFRelease(task);
    return result;
#else
    return false;
#endif
}

bool isOSVersionSupported(int majorVersion) {
    return majorVersion >= 17;
}

}  // namespace mosaic::jit
