/*
 * Mosaic — CoreServices icon compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: direct CoreServices additions plus LaunchServices-to-NSWorkspace routing.
 * Changelog:
 * - 2026-09-04 — add private LaunchServices process/registration contracts used by Xcode 27.
 * - 2026-09-04 — route public LaunchServices discovery/open APIs through Mosaic NSWorkspace.
 * - 2026-08-28 — add the typed GetIconRef and ReleaseIconRef ABI.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdint.h>
#include <stddef.h>

typedef struct MosaicIconRefOpaque* MosaicIconRef;

__attribute__((used, visibility("default")))
int32_t GetIconRef(int16_t volumeReference,
                   uint32_t creator,
                   uint32_t iconType,
                   MosaicIconRef* iconRef) {
    (void)volumeReference;
    (void)creator;
    (void)iconType;
    if (iconRef != NULL) {
        *iconRef = NULL;
    }
    return -43; // fnfErr: the optional macOS icon service is unavailable on iOS.
}

__attribute__((used, visibility("default")))
int32_t ReleaseIconRef(MosaicIconRef iconRef) {
    (void)iconRef;
    return 0;
}


__attribute__((used, visibility("default")))
int32_t CSBackupSetItemExcluded(CFURLRef item,
                                Boolean exclude,
                                Boolean excludeByPath) {
    (void)excludeByPath;
    if (item == NULL) return -50; /* paramErr */
    CFErrorRef error = NULL;
    const Boolean ok = CFURLSetResourcePropertyForKey(
        item, kCFURLIsExcludedFromBackupKey,
        exclude ? kCFBooleanTrue : kCFBooleanFalse, &error);
    if (error != NULL) CFRelease(error);
    return ok ? 0 : -36; /* ioErr */
}

__attribute__((used, visibility("default")))
Boolean CSBackupIsItemExcluded(CFURLRef item, Boolean* excludeByPath) {
    if (excludeByPath != NULL) *excludeByPath = false;
    if (item == NULL) return false;
    CFTypeRef value = NULL;
    CFErrorRef error = NULL;
    const Boolean ok = CFURLCopyResourcePropertyForKey(
        item, kCFURLIsExcludedFromBackupKey, &value, &error);
    Boolean excluded = false;
    if (ok && value != NULL && CFGetTypeID(value) == CFBooleanGetTypeID())
        excluded = CFBooleanGetValue((CFBooleanRef)value);
    if (value != NULL) CFRelease(value);
    if (error != NULL) CFRelease(error);
    return excluded;
}


/* LaunchServices public API bridge. Apple maps these deprecated C functions to
 * NSWorkspace; Mosaic does the same so discovery and launch policy remain
 * centralized in MosaicAppKitWorkspace rather than growing a second registry. */
typedef uint32_t MosaicLSRolesMask;

/* Private LaunchServices keys are opaque tokens to clients.  Give the PID key
 * a stable, non-null identity so desktop callers can pass it back to the
 * compatibility functions instead of observing shimgen's loader-only NULL. */
__attribute__((used, visibility("default")))
CFStringRef const _kLSPIDKey = CFSTR("dev.mosaic.launchservices.pid");

enum {
    MosaicParamErr = -50,
    MosaicLSApplicationNotFoundErr = -10814,
};

static id MosaicSharedWorkspace(void) {
    Class workspaceClass = objc_getClass("NSWorkspace");
    if (workspaceClass == Nil) return nil;
    SEL selector = sel_registerName("sharedWorkspace");
    Class metaclass = object_getClass(workspaceClass);
    if (metaclass == Nil || !class_respondsToSelector(metaclass, selector)) return nil;
    return ((id (*)(id, SEL))objc_msgSend)((id)workspaceClass, selector);
}

static id MosaicWorkspaceObjectForSelector(const char* selectorName, id argument) {
    id workspace = MosaicSharedWorkspace();
    if (workspace == nil) return nil;
    SEL selector = sel_registerName(selectorName);
    Class cls = object_getClass(workspace);
    if (cls == Nil || !class_respondsToSelector(cls, selector)) return nil;
    return ((id (*)(id, SEL, id))objc_msgSend)(workspace, selector, argument);
}

static Boolean MosaicWorkspaceBoolForSelector(const char* selectorName, id argument) {
    id workspace = MosaicSharedWorkspace();
    if (workspace == nil) return false;
    SEL selector = sel_registerName(selectorName);
    Class cls = object_getClass(workspace);
    if (cls == Nil || !class_respondsToSelector(cls, selector)) return false;
    return ((BOOL (*)(id, SEL, id))objc_msgSend)(workspace, selector, argument) ? true : false;
}

static void MosaicSetLSApplicationNotFoundError(CFErrorRef* outError) {
    if (outError == NULL) return;
    *outError = CFErrorCreate(kCFAllocatorDefault, kCFErrorDomainOSStatus,
                              MosaicLSApplicationNotFoundErr, NULL);
}

__attribute__((used, visibility("default")))
CFArrayRef LSCopyApplicationURLsForBundleIdentifier(CFStringRef bundleIdentifier,
                                                     CFErrorRef* outError) {
    if (outError != NULL) *outError = NULL;
    if (bundleIdentifier == NULL) {
        MosaicSetLSApplicationNotFoundError(outError);
        return NULL;
    }
    CFArrayRef urls = (__bridge CFArrayRef)MosaicWorkspaceObjectForSelector(
        "URLsForApplicationsWithBundleIdentifier:", (__bridge id)bundleIdentifier);
    if (urls == NULL || CFArrayGetCount(urls) == 0) {
        MosaicSetLSApplicationNotFoundError(outError);
        return NULL;
    }
    return CFRetain(urls);
}

__attribute__((used, visibility("default")))
CFArrayRef LSCopyApplicationURLsForURL(CFURLRef url, MosaicLSRolesMask roleMask) {
    (void)roleMask;
    if (url == NULL) return NULL;
    CFArrayRef urls = (__bridge CFArrayRef)MosaicWorkspaceObjectForSelector(
        "URLsForApplicationsToOpenURL:", (__bridge id)url);
    return urls != NULL && CFArrayGetCount(urls) > 0 ? CFRetain(urls) : NULL;
}

__attribute__((used, visibility("default")))
CFURLRef LSCopyDefaultApplicationURLForURL(CFURLRef url, MosaicLSRolesMask roleMask,
                                           CFErrorRef* outError) {
    (void)roleMask;
    if (outError != NULL) *outError = NULL;
    if (url == NULL) {
        MosaicSetLSApplicationNotFoundError(outError);
        return NULL;
    }
    CFURLRef applicationURL = (__bridge CFURLRef)MosaicWorkspaceObjectForSelector(
        "URLForApplicationToOpenURL:", (__bridge id)url);
    if (applicationURL == NULL) {
        MosaicSetLSApplicationNotFoundError(outError);
        return NULL;
    }
    return CFRetain(applicationURL);
}

__attribute__((used, visibility("default")))
CFURLRef LSCopyDefaultApplicationURLForContentType(CFStringRef contentType,
                                                   MosaicLSRolesMask roleMask,
                                                   CFErrorRef* outError) {
    (void)roleMask;
    if (outError != NULL) *outError = NULL;
    if (contentType == NULL) {
        MosaicSetLSApplicationNotFoundError(outError);
        return NULL;
    }
    CFURLRef applicationURL = (__bridge CFURLRef)MosaicWorkspaceObjectForSelector(
        "URLForApplicationToOpenContentType:", (__bridge id)contentType);
    if (applicationURL == NULL) {
        MosaicSetLSApplicationNotFoundError(outError);
        return NULL;
    }
    return CFRetain(applicationURL);
}

__attribute__((used, visibility("default")))
int32_t LSOpenCFURLRef(CFURLRef url, CFURLRef* outLaunchedURL) {
    if (outLaunchedURL != NULL) *outLaunchedURL = NULL;
    if (url == NULL) return MosaicParamErr;
    if (!MosaicWorkspaceBoolForSelector("openURL:", (__bridge id)url))
        return MosaicLSApplicationNotFoundErr;
    if (outLaunchedURL != NULL) {
        CFURLRef applicationURL = (__bridge CFURLRef)MosaicWorkspaceObjectForSelector(
            "URLForApplicationToOpenURL:", (__bridge id)url);
        *outLaunchedURL = applicationURL != NULL ? CFRetain(applicationURL) : CFRetain(url);
    }
    return 0;
}

/* Xcode 27 uses the pre-10.15 private LaunchServices process API to discover
 * already-running tools.  iOS has no equivalent desktop application-session
 * registry inside the runner, so expose the conservative semantics Mosaic
 * actually has: there are no independently registered desktop processes. */
__attribute__((used, visibility("default")))
CFArrayRef _LSCopyMatchingApplicationsWithItems(int32_t sessionID,
                                                 int32_t itemCount,
                                                 const CFStringRef* itemKeys,
                                                 const CFTypeRef* itemValues) {
    (void)sessionID;
    (void)itemCount;
    (void)itemKeys;
    (void)itemValues;
    return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}

static int32_t MosaicCurrentProcessIdentifier(void) {
    Class processInfoClass = objc_getClass("NSProcessInfo");
    if (processInfoClass == Nil) return 0;
    SEL processInfoSelector = sel_registerName("processInfo");
    SEL pidSelector = sel_registerName("processIdentifier");
    id processInfo = ((id (*)(id, SEL))objc_msgSend)((id)processInfoClass, processInfoSelector);
    if (processInfo == nil) return 0;
    return ((int32_t (*)(id, SEL))objc_msgSend)(processInfo, pidSelector);
}

__attribute__((used, visibility("default")))
CFTypeRef _LSCopyApplicationInformationItem(int32_t sessionID,
                                            CFTypeRef application,
                                            CFStringRef key) {
    (void)sessionID;
    (void)application;
    if (key == NULL || CFEqual(key, _kLSPIDKey)) {
        int32_t pid = MosaicCurrentProcessIdentifier();
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pid);
    }
    return CFRetain(kCFNull);
}

__attribute__((used, visibility("default")))
int32_t _LSRegisterURLWithOptions(CFURLRef url, uint32_t options) {
    (void)options;
    if (url == NULL) return MosaicParamErr;
    /* Registration only feeds the macOS LaunchServices database.  Mosaic's
     * application registry is VFS/library-backed, so accepting the URL is the
     * correct no-op rather than attempting to mutate iOS LaunchServices. */
    return 0;
}

/* FSEvents has no iOS backend.  Clients that only inspect a stream's watched
 * roots receive a valid empty Copy object and can continue in polling mode. */
__attribute__((used, visibility("default")))
CFArrayRef FSEventStreamCopyPathsBeingWatched(void* stream) {
    (void)stream;
    return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}
