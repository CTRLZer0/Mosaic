/*
 * Mosaic — guest process identity virtualization.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Makes Foundation report the active guest as the process-level application.
 * The same implementation is linked by ApplicationRuntime and the AOT runner.
 */

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include <mosaic/foundation/GuestProcessContext.h>
#include <pthread.h>

namespace {

pthread_mutex_t gContextLock = PTHREAD_MUTEX_INITIALIZER;
NSBundle* gGuestBundle = nil;
NSArray<NSString*>* gGuestArguments = nil;
NSString* gGuestProcessName = nil;
bool gInstalled = false;

IMP gOriginalMainBundle = nullptr;
IMP gOriginalArguments = nullptr;
IMP gOriginalProcessName = nullptr;
template <typename T>
void ReplaceContextObject(T& slot, T replacement) {
#if __has_feature(objc_arc)
    slot = replacement;
#else
    [replacement retain];
    [slot release];
    slot = replacement;
#endif
}

id MosaicMainBundle(id self, SEL selector) {
    pthread_mutex_lock(&gContextLock);
    NSBundle* bundle = gGuestBundle;
    pthread_mutex_unlock(&gContextLock);
    if (bundle != nil) return bundle;
    using Function = id (*)(id, SEL);
    auto original = reinterpret_cast<Function>(gOriginalMainBundle);
    return original != nullptr ? original(self, selector) : nil;
}
id MosaicArguments(id self, SEL selector) {
    pthread_mutex_lock(&gContextLock);
    NSArray<NSString*>* arguments = gGuestArguments;
    pthread_mutex_unlock(&gContextLock);
    if (arguments != nil) return arguments;
    using Function = id (*)(id, SEL);
    auto original = reinterpret_cast<Function>(gOriginalArguments);
    return original != nullptr ? original(self, selector) : nil;
}

id MosaicProcessName(id self, SEL selector) {
    pthread_mutex_lock(&gContextLock);
    NSString* processName = gGuestProcessName;
    pthread_mutex_unlock(&gContextLock);
    if (processName != nil) return processName;
    using Function = id (*)(id, SEL);
    auto original = reinterpret_cast<Function>(gOriginalProcessName);
    return original != nullptr ? original(self, selector) : nil;
}

bool InstallSwizzles(void) {
    static dispatch_once_t onceToken;
    static bool success = false;
    dispatch_once(&onceToken, ^{
        Class bundleClass = objc_getClass("NSBundle");
        Class processInfoClass = objc_getClass("NSProcessInfo");
        if (bundleClass == Nil || processInfoClass == Nil) return;

        Method mainBundle = class_getClassMethod(bundleClass, @selector(mainBundle));
        id processInfo = [NSProcessInfo processInfo];
        Class concreteProcessInfo = object_getClass(processInfo);
        Method arguments = class_getInstanceMethod(concreteProcessInfo, @selector(arguments));
        Method processName = class_getInstanceMethod(concreteProcessInfo, @selector(processName));
        if (mainBundle == nullptr || arguments == nullptr || processName == nullptr) return;

        gOriginalMainBundle = method_setImplementation(
            mainBundle, reinterpret_cast<IMP>(MosaicMainBundle));
        gOriginalArguments = method_getImplementation(arguments);
        if (!class_addMethod(concreteProcessInfo, @selector(arguments),
                             reinterpret_cast<IMP>(MosaicArguments),
                             method_getTypeEncoding(arguments))) {
            method_setImplementation(arguments, reinterpret_cast<IMP>(MosaicArguments));
        }
        gOriginalProcessName = method_getImplementation(processName);
        if (!class_addMethod(concreteProcessInfo, @selector(processName),
                             reinterpret_cast<IMP>(MosaicProcessName),
                             method_getTypeEncoding(processName))) {
            method_setImplementation(processName, reinterpret_cast<IMP>(MosaicProcessName));
        }
        success = true;
    });
    return success;
}
}  // namespace

MOSAICGuestProcessContextResult MOSAICGuestProcessContextSetBundlePath(const char* bundlePath) {
    if (bundlePath == nullptr || bundlePath[0] != '/')
        return MOSAICGuestProcessContextInvalidArgument;
    if (!InstallSwizzles()) return MOSAICGuestProcessContextFoundationUnavailable;

    NSString* path = [NSString stringWithUTF8String:bundlePath];
    if (path == nil) return MOSAICGuestProcessContextInvalidUTF8;
    NSBundle* bundle = [NSBundle bundleWithPath:path];
    if (bundle == nil) return MOSAICGuestProcessContextInvalidBundle;

    pthread_mutex_lock(&gContextLock);
    ReplaceContextObject(gGuestBundle, bundle);
    gInstalled = true;
    pthread_mutex_unlock(&gContextLock);
    return MOSAICGuestProcessContextOK;
}
MOSAICGuestProcessContextResult MOSAICGuestProcessContextSetArguments(
    int argc, const char* const* argv) {
    if (argc < 0 || (argc > 0 && argv == nullptr))
        return MOSAICGuestProcessContextInvalidArgument;
    if (!InstallSwizzles()) return MOSAICGuestProcessContextFoundationUnavailable;

    NSMutableArray<NSString*>* arguments = [NSMutableArray arrayWithCapacity:(NSUInteger)argc];
    for (int index = 0; index < argc; ++index) {
        if (argv[index] == nullptr) return MOSAICGuestProcessContextInvalidArgument;
        NSString* value = [NSString stringWithUTF8String:argv[index]];
        if (value == nil) return MOSAICGuestProcessContextInvalidUTF8;
        [arguments addObject:value];
    }
    NSString* processName = arguments.count > 0
        ? arguments.firstObject.lastPathComponent : @"MosaicGuest";

    pthread_mutex_lock(&gContextLock);
    ReplaceContextObject(gGuestArguments, (NSArray<NSString*>*)arguments);
    ReplaceContextObject(gGuestProcessName, processName);
    gInstalled = true;
    pthread_mutex_unlock(&gContextLock);
    return MOSAICGuestProcessContextOK;
}
void MOSAICGuestProcessContextReset(void) {
    pthread_mutex_lock(&gContextLock);
    ReplaceContextObject(gGuestBundle, (NSBundle*)nil);
    ReplaceContextObject(gGuestArguments, (NSArray<NSString*>*)nil);
    ReplaceContextObject(gGuestProcessName, (NSString*)nil);
    gInstalled = false;
    pthread_mutex_unlock(&gContextLock);
}

bool MOSAICGuestProcessContextIsInstalled(void) {
    pthread_mutex_lock(&gContextLock);
    const bool installed = gInstalled;
    pthread_mutex_unlock(&gContextLock);
    return installed;
}
