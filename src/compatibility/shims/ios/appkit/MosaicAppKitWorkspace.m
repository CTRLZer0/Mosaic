/*
 * Mosaic — AppKit workspace compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: typed NSWorkspace and NSRunningApplication process/application metadata.
 * Changelog:
 * - 2026-09-04 — add guest-aware application discovery used by the LaunchServices facade.
 * - 2026-08-30 — implement NSWorkspace content-type icon lookup used by Qt Cocoa focus handling.
 * - 2026-08-28 — tighten Objective-C runtime declarations and running-app getters.
 * - 2026-08-28 — replace identity-only workspace/process stubs with conservative typed behavior.
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <mach/machine.h>
#include <unistd.h>

static char kRunningApplicationHiddenKey;

static void MosaicWorkspaceInstall(Class cls, const char* selectorName, IMP implementation,
                                   const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    if (class_getInstanceMethod(cls, selector) == NULL) {
        class_addMethod(cls, selector, implementation, types);
    }
}

static void MosaicWorkspaceInstallClass(Class cls, const char* selectorName, IMP implementation,
                                        const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    if (class_getClassMethod(cls, selector) == NULL) {
        class_addMethod(object_getClass(cls), selector, implementation, types);
    }
}

static id CurrentRunningApplication(id self, SEL _cmd) {
    (void)_cmd;
    static id application;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        application = [[self alloc] init];
    });
    return application;
}

static id RunningApplicationWithPID(id self, SEL _cmd, int pid) {
    (void)_cmd;
    return pid == getpid() ? CurrentRunningApplication(self, _cmd) : nil;
}

static int RunningProcessIdentifier(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return getpid();
}

static NSString* RunningBundleIdentifier(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NSBundle.mainBundle.bundleIdentifier;
}

static NSString* RunningLocalizedName(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    NSDictionary* info = NSBundle.mainBundle.infoDictionary;
    NSString* name = info[@"CFBundleDisplayName"] ?: info[@"CFBundleName"];
    if (name.length == 0) name = NSProcessInfo.processInfo.processName;
    return name ?: @"Mosaic Guest";
}

static NSURL* RunningExecutableURL(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NSBundle.mainBundle.executableURL;
}

static NSURL* RunningBundleURL(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NSBundle.mainBundle.bundleURL;
}

static BOOL RunningIsHidden(id self, SEL _cmd) {
    (void)_cmd;
    NSNumber* value = objc_getAssociatedObject(self, &kRunningApplicationHiddenKey);
    return value != nil ? value.boolValue : NO;
}

static BOOL RunningIsActive(id self, SEL _cmd) {
    return !RunningIsHidden(self, _cmd);
}

static BOOL RunningIsTerminated(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NO;
}

static BOOL RunningFinishedLaunching(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return YES;
}

static BOOL RunningOwnsMenuBar(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return YES;
}

static NSInteger RunningActivationPolicy(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return 0; // NSApplicationActivationPolicyRegular
}

static NSInteger RunningExecutableArchitecture(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return CPU_TYPE_ARM64;
}

static BOOL RunningActivate(id self, SEL _cmd, NSUInteger options) {
    (void)_cmd;
    (void)options;
    objc_setAssociatedObject(self, &kRunningApplicationHiddenKey, @NO,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return YES;
}

static BOOL RunningHide(id self, SEL _cmd) {
    (void)_cmd;
    objc_setAssociatedObject(self, &kRunningApplicationHiddenKey, @YES,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return YES;
}

static BOOL RunningUnhide(id self, SEL _cmd) {
    (void)_cmd;
    objc_setAssociatedObject(self, &kRunningApplicationHiddenKey, @NO,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return YES;
}

static BOOL RunningRefuseTermination(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    // A guest must never terminate the Mosaic host/runner process through an
    // AppKit compatibility call. Process lifecycle belongs to Mosaic runtime.
    return NO;
}

static id SharedWorkspace(id self, SEL _cmd) {
    (void)_cmd;
    static id workspace;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        workspace = [[self alloc] init];
    });
    return workspace;
}

static id WorkspaceCurrentApplication(void) {
    Class cls = NSClassFromString(@"NSRunningApplication");
    if (cls == Nil) return nil;
    SEL selector = sel_registerName("currentApplication");
    if (![cls respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(cls, selector);
}

static NSArray* WorkspaceRunningApplications(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    id current = WorkspaceCurrentApplication();
    return current != nil ? @[current] : @[];
}

static id WorkspaceFrontmostApplication(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return WorkspaceCurrentApplication();
}

static NSNotificationCenter* WorkspaceNotificationCenter(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    static NSNotificationCenter* center;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        center = [[NSNotificationCenter alloc] init];
    });
    return center;
}

static NSBundle* WorkspaceGuestBundle(void) {
    const char* guestBundlePath = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (guestBundlePath != NULL && guestBundlePath[0] != '\0') {
        NSString* path = [NSString stringWithUTF8String:guestBundlePath];
        NSBundle* bundle = path.length > 0 ? [NSBundle bundleWithPath:path] : nil;
        if (bundle != nil) return bundle;
    }
    return NSBundle.mainBundle;
}

static NSURL* WorkspaceURLForBundleIdentifier(id self, SEL _cmd, NSString* bundleIdentifier) {
    (void)self;
    (void)_cmd;
    NSBundle* bundle = WorkspaceGuestBundle();
    if (bundleIdentifier.length == 0 ||
        ![bundleIdentifier isEqualToString:bundle.bundleIdentifier]) {
        return nil;
    }
    return bundle.bundleURL;
}

static NSArray* WorkspaceURLsForBundleIdentifier(id self, SEL _cmd, NSString* bundleIdentifier) {
    NSURL* url = WorkspaceURLForBundleIdentifier(self, _cmd, bundleIdentifier);
    return url != nil ? @[url] : @[];
}

static BOOL WorkspaceGuestHandlesContentType(NSString* contentType) {
    if (contentType.length == 0) return NO;
    NSArray* documentTypes = WorkspaceGuestBundle().infoDictionary[@"CFBundleDocumentTypes"];
    if (![documentTypes isKindOfClass:NSArray.class]) return NO;
    for (NSDictionary* declaration in documentTypes) {
        if (![declaration isKindOfClass:NSDictionary.class]) continue;
        NSArray* contentTypes = declaration[@"LSItemContentTypes"];
        if (![contentTypes isKindOfClass:NSArray.class]) continue;
        for (NSString* declaredType in contentTypes) {
            if (![declaredType isKindOfClass:NSString.class]) continue;
            if ([declaredType isEqualToString:@"*"] ||
                [declaredType caseInsensitiveCompare:contentType] == NSOrderedSame) {
                return YES;
            }
        }
    }
    return NO;
}

static BOOL WorkspaceGuestHandlesURL(NSURL* url) {
    if (url == nil) return NO;
    NSBundle* bundle = WorkspaceGuestBundle();
    NSDictionary* info = bundle.infoDictionary;
    if (url.isFileURL) {
        NSString* bundlePath = bundle.bundleURL.standardizedURL.path;
        NSString* itemPath = url.standardizedURL.path;
        if (bundlePath.length > 0 &&
            ([itemPath isEqualToString:bundlePath] ||
             [itemPath hasPrefix:[bundlePath stringByAppendingString:@"/"]])) {
            return YES;
        }
        NSString* extension = url.pathExtension.lowercaseString;
        NSArray* documentTypes = info[@"CFBundleDocumentTypes"];
        if (![documentTypes isKindOfClass:NSArray.class]) return NO;
        for (NSDictionary* declaration in documentTypes) {
            if (![declaration isKindOfClass:NSDictionary.class]) continue;
            NSArray* extensions = declaration[@"CFBundleTypeExtensions"];
            if (![extensions isKindOfClass:NSArray.class]) continue;
            for (NSString* declaredExtension in extensions) {
                if (![declaredExtension isKindOfClass:NSString.class]) continue;
                NSString* normalized = declaredExtension.lowercaseString;
                if ([normalized isEqualToString:@"*"] ||
                    (extension.length > 0 && [normalized isEqualToString:extension])) {
                    return YES;
                }
            }
        }
        return NO;
    }

    NSString* scheme = url.scheme.lowercaseString;
    if (scheme.length == 0) return NO;
    NSArray* urlTypes = info[@"CFBundleURLTypes"];
    if (![urlTypes isKindOfClass:NSArray.class]) return NO;
    for (NSDictionary* declaration in urlTypes) {
        if (![declaration isKindOfClass:NSDictionary.class]) continue;
        NSArray* schemes = declaration[@"CFBundleURLSchemes"];
        if (![schemes isKindOfClass:NSArray.class]) continue;
        for (NSString* declaredScheme in schemes) {
            if ([declaredScheme isKindOfClass:NSString.class] &&
                [declaredScheme.lowercaseString isEqualToString:scheme]) {
                return YES;
            }
        }
    }
    return NO;
}

static NSArray* WorkspaceURLsForApplicationsToOpenURL(id self, SEL _cmd, NSURL* url) {
    (void)self;
    (void)_cmd;
    NSURL* applicationURL = WorkspaceGuestBundle().bundleURL;
    return applicationURL != nil && WorkspaceGuestHandlesURL(url) ? @[applicationURL] : @[];
}

static NSURL* WorkspaceURLForApplicationToOpenURL(id self, SEL _cmd, NSURL* url) {
    NSArray* urls = WorkspaceURLsForApplicationsToOpenURL(self, _cmd, url);
    return urls.firstObject;
}

static NSURL* WorkspaceURLForApplicationToOpenContentType(id self, SEL _cmd, NSString* contentType) {
    (void)self;
    (void)_cmd;
    return WorkspaceGuestHandlesContentType(contentType) ? WorkspaceGuestBundle().bundleURL : nil;
}

static NSString* WorkspacePathForBundleIdentifier(id self, SEL _cmd, NSString* bundleIdentifier) {
    NSURL* url = WorkspaceURLForBundleIdentifier(self, _cmd, bundleIdentifier);
    return url.path;
}

static NSString* WorkspaceFullPathForApplication(id self, SEL _cmd, NSString* applicationName) {
    (void)self;
    (void)_cmd;
    NSString* current = RunningLocalizedName(nil, NULL);
    return [applicationName isEqualToString:current] ? NSBundle.mainBundle.bundlePath : nil;
}

static BOOL WorkspaceOpenURL(id self, SEL _cmd, NSURL* url) {
    (void)self;
    (void)_cmd;
    (void)url;
    // App-extension execution has no general UIApplication launch authority.
    // Return the real capability state instead of claiming a launch succeeded.
    return NO;
}

static BOOL WorkspaceOpenFile(id self, SEL _cmd, NSString* path) {
    (void)self;
    (void)_cmd;
    (void)path;
    return NO;
}

static BOOL WorkspaceOpenFileWithApplication(id self, SEL _cmd, NSString* path,
                                             NSString* application) {
    (void)self;
    (void)_cmd;
    (void)path;
    (void)application;
    return NO;
}

static BOOL WorkspaceSelectFile(id self, SEL _cmd, NSString* path, NSString* rootPath) {
    (void)self;
    (void)_cmd;
    (void)path;
    (void)rootPath;
    return NO;
}

static BOOL WorkspaceIsFilePackage(id self, SEL _cmd, NSString* path) {
    (void)self;
    (void)_cmd;
    if (path.length == 0) return NO;
    NSNumber* isPackage = nil;
    NSError* error = nil;
    BOOL success = [[NSURL fileURLWithPath:path] getResourceValue:&isPackage
                                                          forKey:NSURLIsPackageKey
                                                           error:&error];
    return success && error == nil && isPackage.boolValue;
}

static id WorkspacePlaceholderImage(void) {
    Class imageClass = NSClassFromString(@"NSImage");
    return imageClass != Nil ? [[imageClass alloc] init] : nil;
}

static id WorkspaceIconForFile(id self, SEL _cmd, NSString* path) {
    (void)self;
    (void)_cmd;
    (void)path;
    return WorkspacePlaceholderImage();
}

static id WorkspaceIconForContentType(id self, SEL _cmd, id contentType) {
    (void)self;
    (void)_cmd;
    (void)contentType;
    // Qt only needs an NSImage-compatible object to compare the generic
    // application icon against the bundle icon. No host application lookup is
    // required, and returning a real image object preserves the downstream ABI.
    return WorkspacePlaceholderImage();
}

static NSArray* WorkspaceFileLabels(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return @[];
}

static NSArray* WorkspaceFileLabelColors(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return @[];
}

@interface MOSAICAppKitWorkspaceInstaller : NSObject
@end

@implementation MOSAICAppKitWorkspaceInstaller
+ (void)load {
    Class running = NSClassFromString(@"NSRunningApplication");
    MosaicWorkspaceInstallClass(running, "currentApplication", (IMP)CurrentRunningApplication, "@@:");
    MosaicWorkspaceInstallClass(running, "runningApplicationWithProcessIdentifier:",
                                (IMP)RunningApplicationWithPID, "@@:i");
    MosaicWorkspaceInstall(running, "processIdentifier", (IMP)RunningProcessIdentifier, "i@:");
    MosaicWorkspaceInstall(running, "bundleIdentifier", (IMP)RunningBundleIdentifier, "@@:");
    MosaicWorkspaceInstall(running, "localizedName", (IMP)RunningLocalizedName, "@@:");
    MosaicWorkspaceInstall(running, "executableURL", (IMP)RunningExecutableURL, "@@:");
    MosaicWorkspaceInstall(running, "bundleURL", (IMP)RunningBundleURL, "@@:");
    MosaicWorkspaceInstall(running, "isActive", (IMP)RunningIsActive, "B@:");
    MosaicWorkspaceInstall(running, "isHidden", (IMP)RunningIsHidden, "B@:");
    MosaicWorkspaceInstall(running, "isTerminated", (IMP)RunningIsTerminated, "B@:");
    MosaicWorkspaceInstall(running, "isFinishedLaunching", (IMP)RunningFinishedLaunching, "B@:");
    MosaicWorkspaceInstall(running, "finishedLaunching", (IMP)RunningFinishedLaunching, "B@:");
    MosaicWorkspaceInstall(running, "ownsMenuBar", (IMP)RunningOwnsMenuBar, "B@:");
    MosaicWorkspaceInstall(running, "activationPolicy", (IMP)RunningActivationPolicy, "q@:");
    MosaicWorkspaceInstall(running, "executableArchitecture", (IMP)RunningExecutableArchitecture, "q@:");
    MosaicWorkspaceInstall(running, "activateWithOptions:", (IMP)RunningActivate, "B@:Q");
    MosaicWorkspaceInstall(running, "hide", (IMP)RunningHide, "B@:");
    MosaicWorkspaceInstall(running, "unhide", (IMP)RunningUnhide, "B@:");
    MosaicWorkspaceInstall(running, "terminate", (IMP)RunningRefuseTermination, "B@:");
    MosaicWorkspaceInstall(running, "forceTerminate", (IMP)RunningRefuseTermination, "B@:");

    Class workspace = NSClassFromString(@"NSWorkspace");
    MosaicWorkspaceInstallClass(workspace, "sharedWorkspace", (IMP)SharedWorkspace, "@@:");
    MosaicWorkspaceInstall(workspace, "runningApplications", (IMP)WorkspaceRunningApplications, "@@:");
    MosaicWorkspaceInstall(workspace, "frontmostApplication", (IMP)WorkspaceFrontmostApplication, "@@:");
    MosaicWorkspaceInstall(workspace, "menuBarOwningApplication", (IMP)WorkspaceFrontmostApplication, "@@:");
    MosaicWorkspaceInstall(workspace, "notificationCenter", (IMP)WorkspaceNotificationCenter, "@@:");
    MosaicWorkspaceInstall(workspace, "URLForApplicationWithBundleIdentifier:",
                           (IMP)WorkspaceURLForBundleIdentifier, "@@:@");
    MosaicWorkspaceInstall(workspace, "URLsForApplicationsWithBundleIdentifier:",
                           (IMP)WorkspaceURLsForBundleIdentifier, "@@:@");
    MosaicWorkspaceInstall(workspace, "URLsForApplicationsToOpenURL:",
                           (IMP)WorkspaceURLsForApplicationsToOpenURL, "@@:@");
    MosaicWorkspaceInstall(workspace, "URLForApplicationToOpenURL:",
                           (IMP)WorkspaceURLForApplicationToOpenURL, "@@:@");
    MosaicWorkspaceInstall(workspace, "URLForApplicationToOpenContentType:",
                           (IMP)WorkspaceURLForApplicationToOpenContentType, "@@:@");
    MosaicWorkspaceInstall(workspace, "absolutePathForAppBundleWithIdentifier:",
                           (IMP)WorkspacePathForBundleIdentifier, "@@:@");
    MosaicWorkspaceInstall(workspace, "fullPathForApplication:",
                           (IMP)WorkspaceFullPathForApplication, "@@:@");
    MosaicWorkspaceInstall(workspace, "openURL:", (IMP)WorkspaceOpenURL, "B@:@");
    MosaicWorkspaceInstall(workspace, "openFile:", (IMP)WorkspaceOpenFile, "B@:@");
    MosaicWorkspaceInstall(workspace, "openFile:withApplication:",
                           (IMP)WorkspaceOpenFileWithApplication, "B@:@@");
    MosaicWorkspaceInstall(workspace, "selectFile:inFileViewerRootedAtPath:",
                           (IMP)WorkspaceSelectFile, "B@:@@");
    MosaicWorkspaceInstall(workspace, "isFilePackageAtPath:",
                           (IMP)WorkspaceIsFilePackage, "B@:@");
    MosaicWorkspaceInstall(workspace, "iconForFile:", (IMP)WorkspaceIconForFile, "@@:@");
    MosaicWorkspaceInstall(workspace, "iconForContentType:",
                           (IMP)WorkspaceIconForContentType, "@@:@");
    MosaicWorkspaceInstall(workspace, "fileLabels", (IMP)WorkspaceFileLabels, "@@:");
    MosaicWorkspaceInstall(workspace, "fileLabelColors", (IMP)WorkspaceFileLabelColors, "@@:");
}
@end
