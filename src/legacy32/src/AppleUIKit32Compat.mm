#if defined(__APPLE__)

#import <Foundation/Foundation.h>
#import <TargetConditionals.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include "AppleUIKit32Compat.h"

#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>

namespace mosaic::legacy32::detail {
namespace {

#if TARGET_OS_OSX

std::once_flag gUIKitCompatOnce;
Class gUIDeviceClass = Nil;
id gCurrentDevice = nil;

id constantString(NSString* value) {
    return value;
}

id deviceCurrentDevice(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] {
        gCurrentDevice = [[receiver alloc] init];
    });
    return gCurrentDevice;
}

id deviceSystemName(id, SEL) { return constantString(@"iOS"); }

id deviceSystemVersion(id, SEL) {
    const char* configured = std::getenv("MOSAIC_LEGACY32_IOS_VERSION");
    if (configured != nullptr && configured[0] != '\0') {
        return [NSString stringWithUTF8String:configured];
    }
    // iOS 10.3.4 is the final 32-bit iOS release and is therefore the most
    // useful compatibility identity for ARMv7 applications on desktop hosts.
    return constantString(@"10.3.4");
}

id deviceModel(id, SEL) { return constantString(@"iPhone"); }
id deviceLocalizedModel(id, SEL) { return constantString(@"iPhone"); }
id deviceName(id, SEL) { return constantString(@"Mosaic"); }

int32_t deviceUserInterfaceIdiom(id, SEL) {
    const char* configured = std::getenv("MOSAIC_LEGACY32_UI_IDIOM");
    if (configured != nullptr && configured[0] != '\0') {
        return static_cast<int32_t>(std::strtol(configured, nullptr, 10));
    }
    return 0;  // UIUserInterfaceIdiomPhone
}

int32_t deviceOrientation(id, SEL) { return 1; }  // UIDeviceOrientationPortrait
BOOL deviceMultitaskingSupported(id, SEL) { return YES; }

id deviceIdentifierForVendor(id, SEL) {
    static NSUUID* identifier =
        [[NSUUID alloc] initWithUUIDString:@"4D4F5341-4943-4032-4249-544445564943"];
    return identifier;
}

bool addInstanceMethod(Class cls, const char* selectorName, IMP implementation,
                       const char* encoding) {
    return class_addMethod(cls, sel_registerName(selectorName), implementation, encoding);
}

bool addClassMethod(Class cls, const char* selectorName, IMP implementation,
                    const char* encoding) {
    Class meta = object_getClass(cls);
    return meta != Nil && class_addMethod(meta, sel_registerName(selectorName), implementation, encoding);
}

void registerUIDevice() {
    if (objc_getClass("UIDevice") != Nil) return;
    Class base = objc_getClass("NSObject");
    if (base == Nil) return;
    Class cls = objc_allocateClassPair(base, "UIDevice", 0);
    if (cls == Nil) return;

    addClassMethod(cls, "currentDevice", reinterpret_cast<IMP>(deviceCurrentDevice), "@@:");
    addInstanceMethod(cls, "systemName", reinterpret_cast<IMP>(deviceSystemName), "@@:");
    addInstanceMethod(cls, "systemVersion", reinterpret_cast<IMP>(deviceSystemVersion), "@@:");
    addInstanceMethod(cls, "model", reinterpret_cast<IMP>(deviceModel), "@@:");
    addInstanceMethod(cls, "localizedModel", reinterpret_cast<IMP>(deviceLocalizedModel), "@@:");
    addInstanceMethod(cls, "name", reinterpret_cast<IMP>(deviceName), "@@:");
    addInstanceMethod(cls, "userInterfaceIdiom", reinterpret_cast<IMP>(deviceUserInterfaceIdiom), "i@:");
    addInstanceMethod(cls, "orientation", reinterpret_cast<IMP>(deviceOrientation), "i@:");
    addInstanceMethod(cls, "isMultitaskingSupported",
                      reinterpret_cast<IMP>(deviceMultitaskingSupported), "B@:");
    addInstanceMethod(cls, "identifierForVendor", reinterpret_cast<IMP>(deviceIdentifierForVendor), "@@:");
    objc_registerClassPair(cls);
    gUIDeviceClass = cls;
}

void initializeUIKitCompat() {
    registerUIDevice();
}

void ensureUIKitCompat() {
    std::call_once(gUIKitCompatOnce, initializeUIKitCompat);
}

#endif  // TARGET_OS_OSX

}  // namespace

Class resolveAppleUIKit32CompatClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
    const std::string name(className);
    return objc_getClass(name.c_str());
#else
    const std::string name(className);
    return objc_getClass(name.c_str());
#endif
}

Class resolveAppleUIKit32CompatMetaClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
#endif
    const std::string name(className);
    return objc_getMetaClass(name.c_str());
}

}  // namespace mosaic::legacy32::detail

#endif
