/*
 * Mosaic — macOS framework compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS compatibility classes for optional macOS services.
 * Changelog:
 * - 2026-08-30 — forward OpenGL state/query APIs to GLES and correct scalar return ABIs.
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 * - 2026-08-27 — implement the LaunchServices default-handler entry point.
 * - 2026-08-27 — implement the Accessibility trust query for iOS guests.
 * - 2026-08-27 — expose the Accessibility trust-prompt option key.
 * - 2026-08-28 — expose the Carbon text-input handoff used by Qt 6.
 * - 2026-08-28 — expose the typed icon lookup fallback used by Qt Cocoa.
 * - 2026-08-28 — expose the matching icon release fallback.
 * - 2026-08-28 — correct the four-argument Carbon icon lookup ABI.
 */

#import <Foundation/Foundation.h>

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

// Compatibility surface for macOS-only SDKs used by Chromium. Features that
// have an iOS equivalent are routed to native frameworks by the Mach-O patcher;
// this file only supplies optional desktop services so dyld can construct the
// image. Each stub is deliberately inert until a feature-specific bridge is
// implemented (printing, disk arbitration, global hotkeys, etc.).

// The macOS Swift AppKit overlay is not present on iOS.  MC already depends
// on MosaicAppKitCompat, so expose the one overlay entry point required by
// Swift/Flutter guests from this short install-name provider and forward it
// to the typed AppKit implementation.
extern int NSApplicationMain(int argc, const char* argv[]);
__attribute__((visibility("default")))
int MosaicSwiftNSApplicationMain(int argc, const char* argv[])
    __asm__("$s6AppKit17NSApplicationMainys5Int32VAD_SpySpys4Int8VGSgGtF");
int MosaicSwiftNSApplicationMain(int argc, const char* argv[]) {
    return NSApplicationMain(argc, argv);
}

#define MOSAIC_STUB_CLASS(name) \
    @interface name : NSObject @end \
    @implementation name @end

MOSAIC_STUB_CLASS(CWWiFiClient)
MOSAIC_STUB_CLASS(IOBluetoothDevice)
MOSAIC_STUB_CLASS(IOBluetoothDeviceInquiry)
MOSAIC_STUB_CLASS(IOBluetoothHostController)
MOSAIC_STUB_CLASS(IOBluetoothL2CAPChannel)
MOSAIC_STUB_CLASS(IOBluetoothRFCOMMChannel)
MOSAIC_STUB_CLASS(IOBluetoothSDPServiceRecord)
MOSAIC_STUB_CLASS(IOBluetoothSDPUUID)
MOSAIC_STUB_CLASS(ODNode)
MOSAIC_STUB_CLASS(ODQuery)
MOSAIC_STUB_CLASS(ODRecord)
MOSAIC_STUB_CLASS(ODSession)
MOSAIC_STUB_CLASS(SCContentFilter)
MOSAIC_STUB_CLASS(SCContentSharingPicker)
MOSAIC_STUB_CLASS(SCScreenshotManager)
MOSAIC_STUB_CLASS(SCShareableContent)
MOSAIC_STUB_CLASS(SCStream)
MOSAIC_STUB_CLASS(SCStreamConfiguration)
MOSAIC_STUB_CLASS(SFCertificatePanel)

// DiskManagement.framework is private to macOS. Xcode's IDEKit/DVTFoundation
// only require DMManager during bootstrap to describe the storage hosting
// Xcode/projects. Keep the object ABI typed and conservative: iPad storage is
// internal solid-state storage, while DADiskRef-producing desktop operations
// have no meaningful iOS equivalent and fail closed with nil.
@interface DMManager : NSObject
- (void)setDefaultDASession:(const void*)session;
- (void)done;
- (CFTypeRef)copyRootDisk:(NSError**)error;
- (CFTypeRef)copyDiskForPath:(NSString*)path error:(NSError**)error;
- (BOOL)isOnSameWholeDiskAsRoot:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isAppleDiskImage:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isNetworkDisk:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isSolidStateDisk:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isInternalDisk:(CFTypeRef)disk error:(NSError**)error;
@end

@implementation DMManager
- (void)setDefaultDASession:(const void*)session { (void)session; }
- (void)done {}
- (CFTypeRef)copyRootDisk:(NSError**)error {
    if (error != NULL) *error = nil;
    return NULL;
}
- (CFTypeRef)copyDiskForPath:(NSString*)path error:(NSError**)error {
    (void)path;
    if (error != NULL) *error = nil;
    return NULL;
}
- (BOOL)isOnSameWholeDiskAsRoot:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return YES;
}
- (BOOL)isAppleDiskImage:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return NO;
}
- (BOOL)isNetworkDisk:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return NO;
}
- (BOOL)isSolidStateDisk:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return YES;
}
- (BOOL)isInternalDisk:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return YES;
}
@end

// IconServices.framework is private to macOS. DVTCocoaAdditionsKit only needs
// ISIcon to wrap a file URL before handing the object to NSImage. Preserve the
// typed object and its source URL; rendering remains owned by the AppKit bridge.
@interface ISIcon : NSObject
@property(nonatomic, readonly, copy) NSURL* URL;
@property(nonatomic, readonly) NSUInteger options;
- (instancetype)initWithURL:(NSURL*)URL options:(NSUInteger)options;
@end

@implementation ISIcon {
    NSURL* _URL;
    NSUInteger _options;
}
- (instancetype)initWithURL:(NSURL*)URL options:(NSUInteger)options {
    self = [super init];
    if (self != nil) {
        _URL = [URL copy];
        _options = options;
    }
    return self;
}
- (NSURL*)URL { return _URL; }
- (NSUInteger)options { return _options; }
@end

// OSAnalytics.framework is private to macOS. IDEKit only imports the legacy
// crash-log transformer and its two result keys. Preserve the object ABI and
// provide a deterministic local fallback: readable reports are passed through
// as text, while invalid URLs return an NSError under the canonical error key.
__attribute__((used, visibility("default")))
NSString* const OSATransformResultError = @"xform-error";
__attribute__((used, visibility("default")))
NSString* const OSATransformResultReport = @"symbolicated_log";

@interface OSALegacyXform : NSObject
+ (NSDictionary*)transformURL:(NSURL*)url options:(NSDictionary*)options;
@end

@implementation OSALegacyXform
+ (NSDictionary*)transformURL:(NSURL*)url options:(NSDictionary*)options {
    (void)options;
    NSError* readError = nil;
    NSString* report = url != nil
        ? [NSString stringWithContentsOfURL:url encoding:NSUTF8StringEncoding error:&readError]
        : nil;
    if (report != nil) return @{ OSATransformResultReport : report };
    NSError* error = readError ?: [NSError errorWithDomain:@"dev.mosaic.OSAnalytics"
                                                      code:1
                                                  userInfo:@{NSLocalizedDescriptionKey :
                                                      @"Crash report URL is unavailable in the iOS guest."}];
    return @{ OSATransformResultError : error };
}
@end

// PackageKit.framework is a macOS-only installer service. IDEKit links its
// package inspection/install types even when no install is requested. Keep the
// metadata/preflight surface functional while making actual installation inert.
@interface PKPackage : NSObject { NSURL* _fileURL; }
+ (instancetype)packageWithURL:(NSURL*)url;
- (instancetype)initWithURL:(NSURL*)url options:(id)options;
- (NSURL*)fileURL;
- (NSString*)packageVersion;
@end
@implementation PKPackage
+ (instancetype)packageWithURL:(NSURL*)url { return [[self alloc] initWithURL:url options:nil]; }
- (instancetype)initWithURL:(NSURL*)url options:(id)options {
    (void)options; if ((self = [super init])) _fileURL = [url copy]; return self;
}
- (NSURL*)fileURL { return _fileURL; }
- (NSString*)packageVersion { return @"0"; }
@end

@interface PKPackageSpecifier : NSObject { PKPackage* _package; }
- (instancetype)initWithPackage:(PKPackage*)package;
- (NSString*)displayName;
@end
@implementation PKPackageSpecifier
- (instancetype)initWithPackage:(PKPackage*)package {
    if ((self = [super init])) _package = package; return self;
}
- (NSString*)displayName { return _package.fileURL.lastPathComponent ?: @"Package"; }
@end

@interface PKInstallRequest : NSObject { NSArray* _packages; NSString* _destinationPath; }
+ (instancetype)requestWithPackages:(NSArray*)packages destination:(NSString*)destination;
- (instancetype)initWithPackages:(NSArray*)packages destination:(NSString*)destination;
- (BOOL)performPreflightCheckReturningError:(NSError**)error;
- (uint64_t)totalSizeRequired;
@end
@implementation PKInstallRequest
+ (instancetype)requestWithPackages:(NSArray*)packages destination:(NSString*)destination {
    return [[self alloc] initWithPackages:packages destination:destination];
}
- (instancetype)initWithPackages:(NSArray*)packages destination:(NSString*)destination {
    if ((self = [super init])) { _packages = [packages copy] ?: @[]; _destinationPath = [destination copy]; }
    return self;
}
- (BOOL)performPreflightCheckReturningError:(NSError**)error { if (error) *error = nil; return YES; }
- (uint64_t)totalSizeRequired { return 0; }
@end

@interface PKInstallClient : NSObject
- (instancetype)initWithRequest:(PKInstallRequest*)request delegate:(id)delegate
                         options:(uint64_t)options error:(NSError**)error;
@end
@implementation PKInstallClient
- (instancetype)initWithRequest:(PKInstallRequest*)request delegate:(id)delegate
                         options:(uint64_t)options error:(NSError**)error {
    (void)request; (void)delegate; (void)options; if (error) *error = nil;
    return [super init];
}
@end


// QuickLookUI.framework is macOS-only. Xcode uses its seamless-opening types
// as an optional transition layer around editors/previews. Preserve the typed
// object surface while making desktop window animations inert on iPad.
@interface QLSeamlessOpener : NSObject { id _delegate; id _closerDelegate; NSURL* _applicationURL; }
+ (instancetype)seamlessOpenerWithDelegate:(id)delegate;
- (id)delegate; - (void)setDelegate:(id)delegate;
- (id)closerDelegate; - (void)setCloserDelegate:(id)delegate;
- (NSURL*)applicationURL; - (void)setApplicationURL:(NSURL*)URL;
- (void)openItems:(NSArray*)items; - (void)openItems:(NSArray*)items withOptions:(NSDictionary*)options;
- (int)openItemsSynchronously:(NSArray*)items;
@end
@implementation QLSeamlessOpener
+ (instancetype)seamlessOpenerWithDelegate:(id)delegate { QLSeamlessOpener* o=[[self alloc] init]; o.delegate=delegate; return o; }
- (id)delegate { return _delegate; } - (void)setDelegate:(id)v { _delegate=v; }
- (id)closerDelegate { return _closerDelegate; } - (void)setCloserDelegate:(id)v { _closerDelegate=v; }
- (NSURL*)applicationURL { return _applicationURL; } - (void)setApplicationURL:(NSURL*)v { _applicationURL=[v copy]; }
- (void)openItems:(NSArray*)items { (void)items; }
- (void)openItems:(NSArray*)items withOptions:(NSDictionary*)options { (void)items; (void)options; }
- (int)openItemsSynchronously:(NSArray*)items { (void)items; return 0; }
@end

@interface QLSeamlessDocumentOpener : NSObject { NSURL* _URL; double _loadingProgress; BOOL _opening; }
+ (instancetype)seamlessDocumentOpenerForURL:(NSURL*)URL;
+ (instancetype)existingSeamlessDocumentOpenerForURL:(NSURL*)URL;
+ (BOOL)isSeamlesslyOpeningDocuments;
- (instancetype)initWithURL:(NSURL*)URL; - (NSURL*)URL;
- (void)beginDocumentLoading; - (void)endDocumentLoading;
- (void)beginDocumentOpening; - (void)endDocumentOpening;
- (BOOL)isOpening; - (double)loadingProgress; - (void)setLoadingProgress:(double)value;
@end
@implementation QLSeamlessDocumentOpener
+ (instancetype)seamlessDocumentOpenerForURL:(NSURL*)URL { return [[self alloc] initWithURL:URL]; }
+ (instancetype)existingSeamlessDocumentOpenerForURL:(NSURL*)URL { (void)URL; return nil; }
+ (BOOL)isSeamlesslyOpeningDocuments { return NO; }
- (instancetype)initWithURL:(NSURL*)URL { if ((self=[super init])) _URL=[URL copy]; return self; }
- (NSURL*)URL { return _URL; }
- (void)beginDocumentLoading {} - (void)endDocumentLoading {}
- (void)beginDocumentOpening { _opening=YES; } - (void)endDocumentOpening { _opening=NO; }
- (BOOL)isOpening { return _opening; }
- (double)loadingProgress { return _loadingProgress; } - (void)setLoadingProgress:(double)v { _loadingProgress=v; }
@end

@interface QLSeamlessDocumentCloser : NSObject { id _displayState; }
+ (instancetype)seamlessDocumentCloserForURL:(NSURL*)URL;
+ (instancetype)seamlessDocumentCloserForWindow:(id)window;
+ (instancetype)existingSeamlessDocumentCloserForWindow:(id)window;
- (id)displayState; - (void)setDisplayState:(id)state; - (BOOL)isAnimating;
@end
@implementation QLSeamlessDocumentCloser
+ (instancetype)seamlessDocumentCloserForURL:(NSURL*)URL { (void)URL; return [[self alloc] init]; }
+ (instancetype)seamlessDocumentCloserForWindow:(id)window { (void)window; return [[self alloc] init]; }
+ (instancetype)existingSeamlessDocumentCloserForWindow:(id)window { (void)window; return nil; }
- (id)displayState { return _displayState; } - (void)setDisplayState:(id)v { _displayState=v; }
- (BOOL)isAnimating { return NO; }
@end

// SignpostSupport is a macOS diagnostics helper. Xcode links its extractor and
// subsystem/category allowlist during launch-metric setup, but diagnostics must
// never become a launch dependency on iPad. Preserve typed, stateful objects and
// make filtering permissive; extraction of unavailable macOS log archives
// returns an empty collection instead of failing application bootstrap.
@interface SignpostSupportSubsystemCategoryAllowlist : NSObject
- (void)addSubsystem:(NSString*)subsystem category:(NSString*)category;
- (void)setSubsystemCategoryFilter:(id)filter;
- (BOOL)containsSubsystem:(NSString*)subsystem category:(NSString*)category;
@end
@implementation SignpostSupportSubsystemCategoryAllowlist
- (void)addSubsystem:(NSString*)subsystem category:(NSString*)category { (void)subsystem; (void)category; }
- (void)setSubsystemCategoryFilter:(id)filter { (void)filter; }
- (BOOL)containsSubsystem:(NSString*)subsystem category:(NSString*)category {
    (void)subsystem; (void)category; return YES;
}
@end

@interface SignpostSupportObjectExtractor : NSObject {
    id _subsystemCategoryFilter;
}
@property(nonatomic, strong) id subsystemCategoryFilter;
- (NSArray*)extractObjectsFromURL:(NSURL*)URL error:(NSError**)error;
@end
@implementation SignpostSupportObjectExtractor
@synthesize subsystemCategoryFilter = _subsystemCategoryFilter;
- (NSArray*)extractObjectsFromURL:(NSURL*)URL error:(NSError**)error {
    (void)URL; if (error != NULL) *error = nil; return @[];
}
@end

// ViewBridge is used by Xcode for optional out-of-process desktop UI such as
// Touch Bar simulation. UIKit cannot host those AppKit view services, but the
// class identities and parameter object are required during IDEKit bootstrap.
// Keep them typed and explicitly unavailable rather than advertising a fake
// remote service connection.
@interface NSRemoteViewControllerParameters : NSObject
@property(nonatomic, copy) NSString* serviceName;
@property(nonatomic, copy) NSString* viewControllerClassName;
@end
@implementation NSRemoteViewControllerParameters @end

@interface NSRemoteViewController : NSObject
+ (void)requestViewControllerWithParameters:(NSRemoteViewControllerParameters*)parameters
                          completionHandler:(void (^)(NSRemoteViewController*, NSError*))handler;
- (void)invalidate;
@end
@implementation NSRemoteViewController
+ (void)requestViewControllerWithParameters:(NSRemoteViewControllerParameters*)parameters
                          completionHandler:(void (^)(NSRemoteViewController*, NSError*))handler {
    (void)parameters;
    if (handler != nil) handler(nil, [NSError errorWithDomain:@"dev.mosaic.ViewBridge"
                                                        code:1
                                                    userInfo:@{NSLocalizedDescriptionKey:
                                                        @"macOS remote view services are unavailable on iPad."}]);
}
- (void)invalidate {}
@end

#define MOSAIC_STUB_FUNCTION(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }

// iOS guests cannot obtain macOS Accessibility trust. Returning false keeps
// the desktop feature disabled without presenting a permission prompt while
// preserving the exact C ABI expected by the guest framework.
__attribute__((used, visibility("default")))
Boolean AXIsProcessTrustedWithOptions(CFDictionaryRef options) {
    (void)options;
    return 0;
}

__attribute__((used, visibility("default")))
CFStringRef kAXTrustedCheckOptionPrompt = CFSTR("AXTrustedCheckOptionPrompt");

typedef struct MosaicIconRefOpaque* MosaicIconRef;

__attribute__((used, visibility("default")))
int32_t GetIconRef(int16_t volumeReference, uint32_t creator, uint32_t iconType,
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

MOSAIC_STUB_FUNCTION(AXObserverAddNotification)
MOSAIC_STUB_FUNCTION(AXObserverCreateWithInfoCallback)
MOSAIC_STUB_FUNCTION(AXObserverGetRunLoopSource)
MOSAIC_STUB_FUNCTION(AXTextMarkerCreate)
MOSAIC_STUB_FUNCTION(AXTextMarkerGetBytePtr)
MOSAIC_STUB_FUNCTION(AXTextMarkerGetLength)
MOSAIC_STUB_FUNCTION(AXTextMarkerGetTypeID)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeCopyEndMarker)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeCopyStartMarker)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeCreate)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeGetTypeID)
MOSAIC_STUB_FUNCTION(AXUIElementCopyActionNames)
MOSAIC_STUB_FUNCTION(AXUIElementCopyAttributeNames)
MOSAIC_STUB_FUNCTION(AXUIElementCopyAttributeValue)
MOSAIC_STUB_FUNCTION(AXUIElementCopyParameterizedAttributeNames)
MOSAIC_STUB_FUNCTION(AXUIElementCopyParameterizedAttributeValue)
MOSAIC_STUB_FUNCTION(AXUIElementCreateApplication)
MOSAIC_STUB_FUNCTION(AXUIElementGetTypeID)
MOSAIC_STUB_FUNCTION(AXUIElementPerformAction)
MOSAIC_STUB_FUNCTION(AXUIElementSetAttributeValue)
MOSAIC_STUB_FUNCTION(AXValueCreate)
MOSAIC_STUB_FUNCTION(AXValueGetType)
MOSAIC_STUB_FUNCTION(AXValueGetTypeID)
MOSAIC_STUB_FUNCTION(AXValueGetValue)
MOSAIC_STUB_FUNCTION(GetProcessInformation)
MOSAIC_STUB_FUNCTION(PMCopyPageFormat)
MOSAIC_STUB_FUNCTION(PMCopyPrintSettings)
MOSAIC_STUB_FUNCTION(PMCreatePageFormatWithPMPaper)
MOSAIC_STUB_FUNCTION(PMGetAdjustedPageRect)
MOSAIC_STUB_FUNCTION(PMGetAdjustedPaperRect)
MOSAIC_STUB_FUNCTION(PMGetOrientation)
MOSAIC_STUB_FUNCTION(PMGetPageFormatPaper)
MOSAIC_STUB_FUNCTION(PMPageFormatCreateDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPageFormatCreateWithDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPaperCreateCustom)
MOSAIC_STUB_FUNCTION(PMPaperGetHeight)
MOSAIC_STUB_FUNCTION(PMPaperGetMargins)
MOSAIC_STUB_FUNCTION(PMPaperGetPPDPaperName)
MOSAIC_STUB_FUNCTION(PMPaperGetWidth)
MOSAIC_STUB_FUNCTION(PMPrintSettingsCreateDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPrintSettingsCreateWithDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPrintSettingsSetJobName)
MOSAIC_STUB_FUNCTION(PMPrintSettingsSetValue)
MOSAIC_STUB_FUNCTION(PMPrinterCreateFromPrinterID)
MOSAIC_STUB_FUNCTION(PMPrinterGetID)
MOSAIC_STUB_FUNCTION(PMPrinterGetIndexedPrinterResolution)
MOSAIC_STUB_FUNCTION(PMPrinterGetPaperList)
MOSAIC_STUB_FUNCTION(PMPrinterGetPrinterResolutionCount)
MOSAIC_STUB_FUNCTION(PMPrinterSetOutputResolution)
MOSAIC_STUB_FUNCTION(PMRelease)
MOSAIC_STUB_FUNCTION(PMSessionBeginCGDocumentNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionBeginPageNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionCopyDestinationFormat)
MOSAIC_STUB_FUNCTION(PMSessionCopyDestinationLocation)
MOSAIC_STUB_FUNCTION(PMSessionEndDocumentNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionEndPageNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionGetCGGraphicsContext)
MOSAIC_STUB_FUNCTION(PMSessionGetCurrentPrinter)
MOSAIC_STUB_FUNCTION(PMSessionGetDestinationType)
MOSAIC_STUB_FUNCTION(PMSessionSetCurrentPMPrinter)
MOSAIC_STUB_FUNCTION(PMSessionSetDestination)
MOSAIC_STUB_FUNCTION(PMSessionValidtePageFormat)
MOSAIC_STUB_FUNCTION(PMSessionValidtePrintSettings)
MOSAIC_STUB_FUNCTION(PMSetCollate)
MOSAIC_STUB_FUNCTION(PMSetCopies)
MOSAIC_STUB_FUNCTION(PMSetDuplex)
MOSAIC_STUB_FUNCTION(PMSetOrientation)
MOSAIC_STUB_FUNCTION(SetApplicationIsDaemon)
MOSAIC_STUB_FUNCTION(TransformProcessType)
MOSAIC_STUB_FUNCTION(UAZoomChangeFocus)
MOSAIC_STUB_FUNCTION(UAZoomEnabled)

MOSAIC_STUB_FUNCTION(AEProcessEvent)
MOSAIC_STUB_FUNCTION(CallNextEventHandler)
MOSAIC_STUB_FUNCTION(DisableSecureEventInput)
MOSAIC_STUB_FUNCTION(EnableSecureEventInput)
MOSAIC_STUB_FUNCTION(GetApplicationEventTarget)
MOSAIC_STUB_FUNCTION(GetCurrentKeyModifiers)
MOSAIC_STUB_FUNCTION(GetEventKind)
MOSAIC_STUB_FUNCTION(GetEventParameter)
MOSAIC_STUB_FUNCTION(InstallEventHandler)
MOSAIC_STUB_FUNCTION(LMGetKbdLast)
MOSAIC_STUB_FUNCTION(LMGetKbdType)
MOSAIC_STUB_FUNCTION(ReceiveNextEvent)
MOSAIC_STUB_FUNCTION(RegisterEventHotKey)
MOSAIC_STUB_FUNCTION(ReleaseEvent)
MOSAIC_STUB_FUNCTION(RemoveEventHandler)
MOSAIC_STUB_FUNCTION(TISCopyCurrentASCIICapableKeyboardLayoutInputSource)
MOSAIC_STUB_FUNCTION(TISCopyCurrentKeyboardInputSource)
MOSAIC_STUB_FUNCTION(TISCopyCurrentKeyboardLayoutInputSource)
MOSAIC_STUB_FUNCTION(TISCopyInputMethodKeyboardLayoutOverride)
MOSAIC_STUB_FUNCTION(TISCreateASCIICapableInputSourceList)
MOSAIC_STUB_FUNCTION(TISGetInputSourceProperty)
MOSAIC_STUB_FUNCTION(TSMRemoveDocumentProperty)
MOSAIC_STUB_FUNCTION(TSMSetDocumentProperty)
MOSAIC_STUB_FUNCTION(UnregisterEventHotKey)

MOSAIC_STUB_FUNCTION(DADiskClaim)
MOSAIC_STUB_FUNCTION(DADiskCopyDescription)
MOSAIC_STUB_FUNCTION(DADiskCopyIOMedia)
MOSAIC_STUB_FUNCTION(DADiskCopyWholeDisk)
MOSAIC_STUB_FUNCTION(DADiskCreateFromBSDName)
MOSAIC_STUB_FUNCTION(DADiskEject)
MOSAIC_STUB_FUNCTION(DADiskUnclaim)
MOSAIC_STUB_FUNCTION(DADiskUnmount)
MOSAIC_STUB_FUNCTION(DADissenterCreate)
MOSAIC_STUB_FUNCTION(DADissenterGetStatus)
MOSAIC_STUB_FUNCTION(DADissenterGetStatusString)
MOSAIC_STUB_FUNCTION(DARegisterDiskAppearedCallback)
MOSAIC_STUB_FUNCTION(DARegisterDiskDescriptionChangedCallback)
MOSAIC_STUB_FUNCTION(DARegisterDiskDisappearedCallback)
MOSAIC_STUB_FUNCTION(DASessionCreate)
MOSAIC_STUB_FUNCTION(DASessionScheduleWithRunLoop)
MOSAIC_STUB_FUNCTION(DASessionUnscheduleFromRunLoop)

MOSAIC_STUB_FUNCTION(FFCreateDevice)
MOSAIC_STUB_FUNCTION(FFDeviceCreateEffect)
MOSAIC_STUB_FUNCTION(FFDeviceGetForceFeedbackCapabilities)
MOSAIC_STUB_FUNCTION(FFDeviceReleaseEffect)
MOSAIC_STUB_FUNCTION(FFEffectSetParameters)
MOSAIC_STUB_FUNCTION(FFEffectStart)
MOSAIC_STUB_FUNCTION(FFEffectStop)
MOSAIC_STUB_FUNCTION(FFIsForceFeedback)
MOSAIC_STUB_FUNCTION(FFReleaseDevice)
MOSAIC_STUB_FUNCTION(IOBluetoothPreferenceSetControllerPowerState)
MOSAIC_STUB_FUNCTION(CGLChoosePixelFormat)
MOSAIC_STUB_FUNCTION(CGLReleasePixelFormat)
MOSAIC_STUB_FUNCTION(SMJobBless)

MOSAIC_STUB_FUNCTION(cupsCancelJob2)
MOSAIC_STUB_FUNCTION(cupsCheckDestSupported)
MOSAIC_STUB_FUNCTION(cupsCopyDest)
MOSAIC_STUB_FUNCTION(cupsCopyDestInfo)
MOSAIC_STUB_FUNCTION(cupsDoRequest)
MOSAIC_STUB_FUNCTION(cupsEnumDests)
MOSAIC_STUB_FUNCTION(cupsFindDestDefault)
MOSAIC_STUB_FUNCTION(cupsFindDestSupported)
MOSAIC_STUB_FUNCTION(cupsFreeDestInfo)
MOSAIC_STUB_FUNCTION(cupsFreeDests)
MOSAIC_STUB_FUNCTION(cupsGetNamedDest)
MOSAIC_STUB_FUNCTION(cupsGetOption)
MOSAIC_STUB_FUNCTION(cupsGetResponse)
MOSAIC_STUB_FUNCTION(cupsLastError)
MOSAIC_STUB_FUNCTION(cupsLastErrorString)
MOSAIC_STUB_FUNCTION(cupsLocalizeDestValue)
MOSAIC_STUB_FUNCTION(cupsSendRequest)
MOSAIC_STUB_FUNCTION(cupsServer)
MOSAIC_STUB_FUNCTION(cupsUser)
MOSAIC_STUB_FUNCTION(cupsUserAgent)
MOSAIC_STUB_FUNCTION(cupsWriteRequestData)
MOSAIC_STUB_FUNCTION(httpClose)
MOSAIC_STUB_FUNCTION(httpConnect2)
MOSAIC_STUB_FUNCTION(ippAddBoolean)
MOSAIC_STUB_FUNCTION(ippAddCollection)
MOSAIC_STUB_FUNCTION(ippAddCollections)
MOSAIC_STUB_FUNCTION(ippAddInteger)
MOSAIC_STUB_FUNCTION(ippAddRange)
MOSAIC_STUB_FUNCTION(ippAddString)
MOSAIC_STUB_FUNCTION(ippAddStrings)
MOSAIC_STUB_FUNCTION(ippCopyAttribute)
MOSAIC_STUB_FUNCTION(ippDelete)
MOSAIC_STUB_FUNCTION(ippDeleteAttribute)
MOSAIC_STUB_FUNCTION(ippFindAttribute)
MOSAIC_STUB_FUNCTION(ippFirstAttribute)
MOSAIC_STUB_FUNCTION(ippGetCollection)
MOSAIC_STUB_FUNCTION(ippGetCount)
MOSAIC_STUB_FUNCTION(ippGetGroupTag)
MOSAIC_STUB_FUNCTION(ippGetInteger)
MOSAIC_STUB_FUNCTION(ippGetName)
MOSAIC_STUB_FUNCTION(ippGetRange)
MOSAIC_STUB_FUNCTION(ippGetResolution)
MOSAIC_STUB_FUNCTION(ippGetStatusCode)
MOSAIC_STUB_FUNCTION(ippGetString)
MOSAIC_STUB_FUNCTION(ippNew)
MOSAIC_STUB_FUNCTION(ippNewRequest)
MOSAIC_STUB_FUNCTION(ippNextAttribute)
MOSAIC_STUB_FUNCTION(ippPort)
MOSAIC_STUB_FUNCTION(ippSetVersion)
MOSAIC_STUB_FUNCTION(ippValidteAttributes)
MOSAIC_STUB_FUNCTION(pwgMediaForSize)

//
// OpenGL legacy surface. macOS guests that link OpenGL.framework are patched
// onto @rpath/M8.framework/M8 (the OpenGL alias of this framework). iOS has no
// OpenGL.framework at all. Legacy fixed-function calls remain inert when GLES
// has no equivalent, while modern state/rendering calls are forwarded into the
// EAGL target owned by MosaicAppKitCompat.
//
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef float GLfloat;
typedef float GLclampf;
typedef double GLdouble;
typedef double GLclampd;
typedef void GLvoid;
typedef ptrdiff_t GLintptr;
typedef ptrdiff_t GLsizeiptr;

extern void* MosaicOpenGLESResolve(const char* name);
extern unsigned int MosaicOpenGLDefaultFramebuffer(void);

static unsigned int MosaicGLTraceClearCount;
static unsigned int MosaicGLTraceDrawCount;
static unsigned int MosaicGLTraceBaseVertexCount;
static unsigned int MosaicGLTraceProgramCount;

static void MosaicTraceGL(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "[MosaicOpenGL] ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    fflush(stderr);
    va_end(arguments);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#pragma clang diagnostic ignored "-Wunused-parameter"

#define MOSAIC_GL_STUB(name, ...) \
    __attribute__((visibility("default"))) void name(__VA_ARGS__) { }
#define MOSAIC_GL_RET_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }
#define MOSAIC_GL_DIRECT_VOID(name, signature, arguments) \
    __attribute__((visibility("default"))) void name signature { \
        typedef void (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        if (proc != NULL) proc arguments; \
    }
#define MOSAIC_GL_DIRECT_RET(ret, name, signature, arguments, fallback) \
    __attribute__((visibility("default"))) ret name signature { \
        typedef ret (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        return proc != NULL ? proc arguments : (fallback); \
    }

// Immediate mode and legacy raster
MOSAIC_GL_STUB(glBegin, GLenum)
MOSAIC_GL_STUB(glEnd)
MOSAIC_GL_STUB(glVertex2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex2fv, const GLfloat *)
MOSAIC_GL_STUB(glVertex3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex3fv, const GLfloat *)
MOSAIC_GL_STUB(glVertex4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex4d, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex4fv, const GLfloat *)
MOSAIC_GL_STUB(glColor3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glColor3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glColor3ub, GLubyte, GLubyte, GLubyte)
MOSAIC_GL_STUB(glColor3fv, const GLfloat *)
MOSAIC_GL_STUB(glColor4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glColor4d, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glColor4ub, GLubyte, GLubyte, GLubyte, GLubyte)
MOSAIC_GL_STUB(glColor4fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord1f, GLfloat)
MOSAIC_GL_STUB(glTexCoord1d, GLdouble)
MOSAIC_GL_STUB(glTexCoord1fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glTexCoord2fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glTexCoord3fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord4fv, const GLfloat *)
MOSAIC_GL_STUB(glNormal3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glNormal3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glNormal3fv, const GLfloat *)
MOSAIC_GL_STUB(glMultiTexCoord2f, GLenum, GLfloat, GLfloat)
MOSAIC_GL_STUB(glMultiTexCoord2d, GLenum, GLdouble, GLdouble)
MOSAIC_GL_STUB(glMultiTexCoord2fv, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glEdgeFlag, GLboolean)
MOSAIC_GL_STUB(glRectf, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRectd, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRasterPos2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRasterPos2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRasterPos3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRasterPos3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glBitmap, GLsizei, GLsizei, GLfloat, GLfloat, GLfloat, GLfloat, const GLubyte *)
MOSAIC_GL_STUB(glDrawPixels, GLsizei, GLsizei, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_STUB(glPixelZoom, GLfloat, GLfloat)
MOSAIC_GL_STUB(glPolygonMode, GLenum, GLenum)
MOSAIC_GL_STUB(glLineStipple, GLint, GLushort)
MOSAIC_GL_STUB(glPolygonStipple, const GLubyte *)

// GLES represents depth-range/clear values as GLfloat. Preserve desktop ABI at
// the export and narrow only at the backend boundary.
__attribute__((visibility("default")))
void glClearDepth(GLclampd depth) {
    typedef void (*MosaicProc)(GLclampf);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glClearDepthf");
    if (proc != NULL) proc((GLclampf)depth);
}

__attribute__((visibility("default")))
void glDepthRange(GLclampd nearValue, GLclampd farValue) {
    typedef void (*MosaicProc)(GLclampf, GLclampf);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glDepthRangef");
    if (proc != NULL) proc((GLclampf)nearValue, (GLclampf)farValue);
}

MOSAIC_GL_STUB(glOrtho, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glFrustum, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glClipPlane, GLenum, const GLdouble *)
MOSAIC_GL_STUB(glGetClipPlane, GLenum, GLdouble *)
MOSAIC_GL_STUB(glTexGeni, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexGenfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glGetTexImage, GLenum, GLint, GLenum, GLenum, GLvoid *)

// Fixed-function pipeline (ES 1.x names) and vertex arrays
MOSAIC_GL_STUB(glMatrixMode, GLenum)
MOSAIC_GL_STUB(glLoadIdentity)
MOSAIC_GL_STUB(glLoadMatrixf, const GLfloat *)
MOSAIC_GL_STUB(glLoadMatrixd, const GLdouble *)
MOSAIC_GL_STUB(glMultMatrixf, const GLfloat *)
MOSAIC_GL_STUB(glMultMatrixd, const GLdouble *)
MOSAIC_GL_STUB(glPushMatrix)
MOSAIC_GL_STUB(glPopMatrix)
MOSAIC_GL_STUB(glTranslatef, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTranslated, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRotatef, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRotated, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glScalef, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glScaled, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glEnableClientState, GLenum)
MOSAIC_GL_STUB(glDisableClientState, GLenum)
MOSAIC_GL_STUB(glVertexPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glColorPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glTexCoordPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glNormalPointer, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glInterleavedArrays, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glShadeModel, GLenum)
MOSAIC_GL_STUB(glHint, GLenum, GLenum)
MOSAIC_GL_DIRECT_VOID(glFrontFace, (GLenum mode), (mode))
MOSAIC_GL_DIRECT_VOID(glCullFace, (GLenum mode), (mode))
MOSAIC_GL_DIRECT_VOID(glPolygonOffset, (GLfloat factor, GLfloat units), (factor, units))
MOSAIC_GL_DIRECT_VOID(glLineWidth, (GLfloat width), (width))
MOSAIC_GL_STUB(glPointSize, GLfloat)
MOSAIC_GL_STUB(glPointParameterf, GLenum, GLfloat)
MOSAIC_GL_STUB(glPointParameterfv, GLenum, const GLfloat *)

// Blending, alpha, stencil, depth, lighting
MOSAIC_GL_DIRECT_VOID(glBlendColor,
                      (GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha),
                      (red, green, blue, alpha))
MOSAIC_GL_STUB(glAlphaFunc, GLenum, GLclampf)
MOSAIC_GL_DIRECT_VOID(glDepthFunc, (GLenum function), (function))
MOSAIC_GL_DIRECT_VOID(glStencilFunc, (GLenum function, GLint reference, GLuint mask),
                      (function, reference, mask))
MOSAIC_GL_DIRECT_VOID(glStencilOp, (GLenum fail, GLenum depthFail, GLenum depthPass),
                      (fail, depthFail, depthPass))
MOSAIC_GL_DIRECT_VOID(glStencilFuncSeparate,
                      (GLenum face, GLenum function, GLint reference, GLuint mask),
                      (face, function, reference, mask))
MOSAIC_GL_DIRECT_VOID(glStencilOpSeparate,
                      (GLenum face, GLenum fail, GLenum depthFail, GLenum depthPass),
                      (face, fail, depthFail, depthPass))
MOSAIC_GL_STUB(glLogicOp, GLenum)
MOSAIC_GL_STUB(glColorMaterial, GLenum, GLenum)
MOSAIC_GL_STUB(glMaterialf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glMaterialfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glLightf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glLightfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glLightModelfv, GLenum, const GLfloat *)
MOSAIC_GL_DIRECT_VOID(glClearStencil, (GLint value), (value))
MOSAIC_GL_DIRECT_VOID(glClearDepthf, (GLclampf value), (value))
MOSAIC_GL_DIRECT_VOID(glColorMask,
                      (GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha),
                      (red, green, blue, alpha))
MOSAIC_GL_DIRECT_VOID(glDepthMask, (GLboolean enabled), (enabled))
MOSAIC_GL_DIRECT_VOID(glStencilMask, (GLuint mask), (mask))

// Textures
MOSAIC_GL_STUB(glClientActiveTexture, GLenum)
MOSAIC_GL_STUB(glTexImage1D, GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_DIRECT_VOID(glTexSubImage2D,
                      (GLenum target, GLint level, GLint xOffset, GLint yOffset,
                       GLsizei width, GLsizei height, GLenum format, GLenum type,
                       const GLvoid* pixels),
                      (target, level, xOffset, yOffset, width, height, format, type, pixels))
MOSAIC_GL_DIRECT_VOID(glCopyTexImage2D,
                      (GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y,
                       GLsizei width, GLsizei height, GLint border),
                      (target, level, internalFormat, x, y, width, height, border))
MOSAIC_GL_DIRECT_VOID(glCopyTexSubImage2D,
                      (GLenum target, GLint level, GLint xOffset, GLint yOffset,
                       GLint x, GLint y, GLsizei width, GLsizei height),
                      (target, level, xOffset, yOffset, x, y, width, height))
MOSAIC_GL_DIRECT_VOID(glTexParameterf, (GLenum target, GLenum pname, GLfloat value),
                      (target, pname, value))
MOSAIC_GL_DIRECT_VOID(glTexParameteriv, (GLenum target, GLenum pname, const GLint* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glTexParameterfv, (GLenum target, GLenum pname, const GLfloat* values),
                      (target, pname, values))
MOSAIC_GL_STUB(glTexEnvi, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexEnvf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glTexEnviv, GLenum, GLenum, const GLint *)
MOSAIC_GL_STUB(glTexEnvfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glPixelStoref, GLenum, GLfloat)
MOSAIC_GL_DIRECT_VOID(glGenerateMipmap, (GLenum target), (target))
MOSAIC_GL_DIRECT_RET(GLboolean, glIsTexture, (GLuint texture), (texture), 0)
MOSAIC_GL_DIRECT_VOID(glGetTexParameteriv, (GLenum target, GLenum pname, GLint* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetTexParameterfv, (GLenum target, GLenum pname, GLfloat* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetTexLevelParameteriv,
                      (GLenum target, GLint level, GLenum pname, GLint* values),
                      (target, level, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetTexLevelParameterfv,
                      (GLenum target, GLint level, GLenum pname, GLfloat* values),
                      (target, level, pname, values))

// Framebuffer objects and render buffers
MOSAIC_GL_DIRECT_VOID(glGetRenderbufferParameteriv,
                      (GLenum target, GLenum pname, GLint* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetFramebufferAttachmentParameteriv,
                      (GLenum target, GLenum attachment, GLenum pname, GLint* values),
                      (target, attachment, pname, values))

// Queries, attributes and sync
MOSAIC_GL_STUB(glPushAttrib, GLbitfield)
MOSAIC_GL_STUB(glPopAttrib)
MOSAIC_GL_STUB(glPushClientAttrib, GLbitfield)
MOSAIC_GL_STUB(glPopClientAttrib)
MOSAIC_GL_DIRECT_VOID(glGetFloatv, (GLenum pname, GLfloat* values), (pname, values))
MOSAIC_GL_DIRECT_VOID(glGetBooleanv, (GLenum pname, GLboolean* values), (pname, values))
MOSAIC_GL_STUB(glGetDoublev, GLenum, GLdouble *)
MOSAIC_GL_STUB(glCopyPixels, GLint, GLint, GLsizei, GLsizei, GLenum)

#define MOSAIC_GL_VENDOR 0x1F00
#define MOSAIC_GL_RENDERER 0x1F01
#define MOSAIC_GL_VERSION 0x1F02
#define MOSAIC_GL_EXTENSIONS 0x1F03
#define MOSAIC_GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define MOSAIC_GL_MAJOR_VERSION 0x821B
#define MOSAIC_GL_MINOR_VERSION 0x821C
#define MOSAIC_GL_NUM_EXTENSIONS 0x821D
#define MOSAIC_GL_CONTEXT_FLAGS 0x821E
#define MOSAIC_GL_CONTEXT_PROFILE_MASK 0x9126
#define MOSAIC_GL_FRAMEBUFFER_BINDING 0x8CA6
#define MOSAIC_GL_READ_FRAMEBUFFER_BINDING 0x8CAA

const GLubyte* glGetString(GLenum name) {
    static const GLubyte vendor[] = "Mosaic";
    static const GLubyte renderer[] = "Mosaic OpenGL ES Translation";
    static const GLubyte version[] = "3.2.0 Mosaic OpenGL";
    static const GLubyte shadingLanguageVersion[] = "1.50 Mosaic GLSL";
    static const GLubyte extensions[] = "";

    switch (name) {
        case MOSAIC_GL_VENDOR: return vendor;
        case MOSAIC_GL_RENDERER: return renderer;
        case MOSAIC_GL_VERSION: return version;
        case MOSAIC_GL_SHADING_LANGUAGE_VERSION: return shadingLanguageVersion;
        case MOSAIC_GL_EXTENSIONS: return extensions;
        default: return NULL;
    }
}

const GLubyte* glGetStringi(GLenum name, GLuint index) {
    (void)index;
    if (name == MOSAIC_GL_EXTENSIONS) return NULL;
    return NULL;
}

// Keep only the desktop identity virtualized. Every other query must reflect
// the real EAGL context or callers such as Qt, Coin3D and Dear ImGui restore
// fabricated state. The internal off-screen FBO is translated back to desktop
// default framebuffer zero so guest-visible state remains self-consistent.
void glGetIntegerv(GLenum pname, GLint* data) {
    if (data == NULL) return;
    switch (pname) {
        case MOSAIC_GL_MAJOR_VERSION:
            *data = 3;
            return;
        case MOSAIC_GL_MINOR_VERSION:
            *data = 2;
            return;
        case MOSAIC_GL_NUM_EXTENSIONS:
            *data = 0;
            return;
        case MOSAIC_GL_CONTEXT_FLAGS:
            *data = 0;
            return;
        case MOSAIC_GL_CONTEXT_PROFILE_MASK:
            *data = 0x00000001; // GL_CONTEXT_CORE_PROFILE_BIT
            return;
        default:
            break;
    }

    typedef void (*MosaicProc)(GLenum, GLint*);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glGetIntegerv");
    if (proc == NULL) {
        *data = 0;
        return;
    }
    proc(pname, data);
    if ((pname == MOSAIC_GL_FRAMEBUFFER_BINDING ||
         pname == MOSAIC_GL_READ_FRAMEBUFFER_BINDING) &&
        *data == (GLint)MosaicOpenGLDefaultFramebuffer()) {
        *data = 0;
    }
}

#define MOSAIC_FORWARD_VOID(name, signature, arguments) \
    __attribute__((visibility("default"))) void name signature { \
        typedef void (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        if (proc != NULL) proc arguments; \
    }
#define MOSAIC_FORWARD_RET(ret, name, signature, arguments, fallback) \
    __attribute__((visibility("default"))) ret name signature { \
        typedef ret (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        return proc != NULL ? proc arguments : (fallback); \
    }

MOSAIC_FORWARD_VOID(glActiveTexture, (GLenum texture), (texture))
MOSAIC_FORWARD_VOID(glAttachShader, (GLuint program, GLuint shader), (program, shader))
MOSAIC_FORWARD_VOID(glBindBuffer, (GLenum target, GLuint buffer), (target, buffer))
MOSAIC_FORWARD_VOID(glBindSampler, (GLuint unit, GLuint sampler), (unit, sampler))
MOSAIC_FORWARD_VOID(glBindTexture, (GLenum target, GLuint texture), (target, texture))
MOSAIC_FORWARD_VOID(glBindVertexArray, (GLuint array), (array))
MOSAIC_FORWARD_VOID(glBlendEquation, (GLenum mode), (mode))
MOSAIC_FORWARD_VOID(glBlendEquationSeparate, (GLenum rgb, GLenum alpha), (rgb, alpha))
MOSAIC_FORWARD_VOID(glBlendFunc, (GLenum source, GLenum destination), (source, destination))
MOSAIC_FORWARD_VOID(glBlendFuncSeparate, (GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha),
                    (srcRGB, dstRGB, srcAlpha, dstAlpha))
MOSAIC_FORWARD_VOID(glBufferData, (GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage),
                    (target, size, data, usage))
MOSAIC_FORWARD_VOID(glCompileShader, (GLuint shader), (shader))
MOSAIC_FORWARD_VOID(glDeleteBuffers, (GLsizei count, const GLuint* buffers), (count, buffers))
MOSAIC_FORWARD_VOID(glDeleteProgram, (GLuint program), (program))
MOSAIC_FORWARD_VOID(glDeleteShader, (GLuint shader), (shader))
MOSAIC_FORWARD_VOID(glDeleteTextures, (GLsizei count, const GLuint* textures), (count, textures))
MOSAIC_FORWARD_VOID(glDeleteVertexArrays, (GLsizei count, const GLuint* arrays), (count, arrays))
MOSAIC_FORWARD_VOID(glDisable, (GLenum capability), (capability))
MOSAIC_FORWARD_VOID(glDisableVertexAttribArray, (GLuint index), (index))
MOSAIC_FORWARD_VOID(glEnable, (GLenum capability), (capability))
MOSAIC_FORWARD_VOID(glEnableVertexAttribArray, (GLuint index), (index))
MOSAIC_FORWARD_VOID(glGenBuffers, (GLsizei count, GLuint* buffers), (count, buffers))
MOSAIC_FORWARD_VOID(glGenTextures, (GLsizei count, GLuint* textures), (count, textures))
MOSAIC_FORWARD_VOID(glGenVertexArrays, (GLsizei count, GLuint* arrays), (count, arrays))
MOSAIC_FORWARD_VOID(glBufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size,
                                       const GLvoid* data), (target, offset, size, data))

// OpenGL 1.5 promoted ARB_vertex_buffer_object without changing these ABIs.
// Some macOS CAD libraries still import the extension spellings directly.
// Export both names from the OpenGL facade and route them to the same GLES
// objects so dyld can load those libraries before they query capabilities.
__attribute__((visibility("default")))
void glBindBufferARB(GLenum target, GLuint buffer) {
    glBindBuffer(target, buffer);
}

__attribute__((visibility("default")))
void glBufferDataARB(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    glBufferData(target, size, data, usage);
}

__attribute__((visibility("default")))
void glDeleteBuffersARB(GLsizei count, const GLuint* buffers) {
    glDeleteBuffers(count, buffers);
}

__attribute__((visibility("default")))
void glGenBuffersARB(GLsizei count, GLuint* buffers) {
    glGenBuffers(count, buffers);
}

MOSAIC_FORWARD_VOID(glPixelStorei, (GLenum pname, GLint parameter), (pname, parameter))
MOSAIC_FORWARD_VOID(glScissor, (GLint x, GLint y, GLsizei width, GLsizei height),
                    (x, y, width, height))
MOSAIC_FORWARD_VOID(glTexImage2D, (GLenum target, GLint level, GLint internalFormat,
                                    GLsizei width, GLsizei height, GLint border,
                                    GLenum format, GLenum type, const GLvoid* pixels),
                    (target, level, internalFormat, width, height, border, format, type, pixels))
MOSAIC_FORWARD_VOID(glTexParameteri, (GLenum target, GLenum pname, GLint parameter),
                    (target, pname, parameter))
MOSAIC_FORWARD_VOID(glUniform1i, (GLint location, GLint value), (location, value))
MOSAIC_FORWARD_VOID(glUniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose,
                                          const GLfloat* value),
                    (location, count, transpose, value))
MOSAIC_FORWARD_VOID(glLinkProgram, (GLuint program), (program))
MOSAIC_FORWARD_VOID(glDetachShader, (GLuint program, GLuint shader), (program, shader))
MOSAIC_FORWARD_VOID(glVertexAttribPointer, (GLuint index, GLint size, GLenum type,
                                             GLboolean normalized, GLsizei stride,
                                             const GLvoid* pointer),
                    (index, size, type, normalized, stride, pointer))
MOSAIC_FORWARD_VOID(glFinish, (void), ())
MOSAIC_FORWARD_VOID(glFlush, (void), ())
MOSAIC_FORWARD_VOID(glReadPixels, (GLint x, GLint y, GLsizei width, GLsizei height,
                                    GLenum format, GLenum type, GLvoid* pixels),
                    (x, y, width, height, format, type, pixels))

MOSAIC_FORWARD_RET(GLuint, glCreateProgram, (void), (), 0)
MOSAIC_FORWARD_RET(GLuint, glCreateShader, (GLenum type), (type), 0)
MOSAIC_FORWARD_RET(GLint, glGetAttribLocation, (GLuint program, const char* name),
                    (program, name), -1)
MOSAIC_FORWARD_RET(GLint, glGetUniformLocation, (GLuint program, const char* name),
                    (program, name), -1)
MOSAIC_FORWARD_VOID(glGetShaderiv, (GLuint shader, GLenum pname, GLint* value),
                    (shader, pname, value))
MOSAIC_FORWARD_VOID(glGetProgramiv, (GLuint program, GLenum pname, GLint* value),
                    (program, pname, value))
MOSAIC_FORWARD_VOID(glGetShaderInfoLog, (GLuint shader, GLsizei maxLength, GLsizei* length,
                                          char* infoLog),
                    (shader, maxLength, length, infoLog))
MOSAIC_FORWARD_VOID(glGetProgramInfoLog, (GLuint program, GLsizei maxLength, GLsizei* length,
                                           char* infoLog),
                    (program, maxLength, length, infoLog))
MOSAIC_FORWARD_VOID(glGetVertexAttribiv, (GLuint index, GLenum pname, GLint* value),
                    (index, pname, value))
MOSAIC_FORWARD_VOID(glGetVertexAttribPointerv, (GLuint index, GLenum pname, GLvoid** pointer),
                    (index, pname, pointer))
MOSAIC_FORWARD_RET(GLenum, glGetError, (void), (), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsEnabled, (GLenum capability), (capability), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsProgram, (GLuint program), (program), 0)
MOSAIC_FORWARD_RET(GLenum, glCheckFramebufferStatus, (GLenum target), (target), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsFramebuffer, (GLuint framebuffer), (framebuffer), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsRenderbuffer, (GLuint renderbuffer), (renderbuffer), 0)

__attribute__((visibility("default")))
void glClear(GLbitfield mask) {
    typedef void (*MosaicProc)(GLbitfield);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glClear");
    if (MosaicGLTraceClearCount < 4) {
        ++MosaicGLTraceClearCount;
        MosaicTraceGL("glClear #%u mask=0x%04x", MosaicGLTraceClearCount, mask);
    }
    if (proc != NULL) proc(mask);
}

__attribute__((visibility("default")))
void glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
    typedef void (*MosaicProc)(GLclampf, GLclampf, GLclampf, GLclampf);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glClearColor");
    if (MosaicGLTraceClearCount < 4) {
        MosaicTraceGL("glClearColor %.3f %.3f %.3f %.3f", red, green, blue, alpha);
    }
    if (proc != NULL) proc(red, green, blue, alpha);
}

__attribute__((visibility("default")))
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    typedef void (*MosaicProc)(GLenum, GLsizei, GLenum, const GLvoid*);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glDrawElements");
    if (MosaicGLTraceDrawCount < 8) {
        ++MosaicGLTraceDrawCount;
        MosaicTraceGL("glDrawElements #%u mode=0x%04x count=%d type=0x%04x indices=%p",
                      MosaicGLTraceDrawCount, mode, count, type, indices);
    }
    if (proc != NULL) proc(mode, count, type, indices);
}

__attribute__((visibility("default")))
void glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type,
                              const GLvoid* indices, GLint baseVertex) {
    typedef void (*MosaicProc)(GLenum, GLsizei, GLenum, const GLvoid*);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glDrawElements");
    if (MosaicGLTraceBaseVertexCount < 8) {
        ++MosaicGLTraceBaseVertexCount;
        MosaicTraceGL("glDrawElementsBaseVertex #%u mode=0x%04x count=%d type=0x%04x base=%d indices=%p",
                      MosaicGLTraceBaseVertexCount, mode, count, type,
                      baseVertex, indices);
    }
    if (baseVertex != 0) {
        typedef void (*BaseVertexProc)(GLenum, GLsizei, GLenum, const GLvoid*, GLint);
        static BaseVertexProc baseProc;
        if (baseProc == NULL)
            baseProc = (BaseVertexProc)MosaicOpenGLESResolve("glDrawElementsBaseVertex");
        if (baseProc == NULL)
            baseProc = (BaseVertexProc)MosaicOpenGLESResolve("glDrawElementsBaseVertexEXT");
        if (baseProc != NULL) {
            baseProc(mode, count, type, indices, baseVertex);
            return;
        }
    }
    if (proc != NULL) proc(mode, count, type, indices);
}

__attribute__((visibility("default")))
void glUseProgram(GLuint program) {
    typedef void (*MosaicProc)(GLuint);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glUseProgram");
    if (MosaicGLTraceProgramCount < 8) {
        ++MosaicGLTraceProgramCount;
        MosaicTraceGL("glUseProgram #%u id=%u", MosaicGLTraceProgramCount, program);
    }
    if (proc != NULL) proc(program);
}

__attribute__((visibility("default")))
void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    typedef void (*MosaicProc)(GLint, GLint, GLsizei, GLsizei);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glViewport");
    if (MosaicGLTraceClearCount < 4) {
        MosaicTraceGL("glViewport %d,%d %dx%d", x, y, width, height);
    }
    if (proc != NULL) proc(x, y, width, height);
}

__attribute__((visibility("default")))
void MosaicOpenGLBindFramebuffer(GLenum target, GLuint framebuffer) {
    typedef void (*MosaicProc)(GLenum, GLuint);
    MosaicProc proc = (MosaicProc)MosaicOpenGLESResolve("glBindFramebuffer");
    if (proc != NULL) {
        const GLuint actual = framebuffer == 0 ? MosaicOpenGLDefaultFramebuffer() : framebuffer;
        proc(target, actual);
    }
}

__attribute__((visibility("default")))
void glBindFramebuffer(GLenum target, GLuint framebuffer) {
    MosaicOpenGLBindFramebuffer(target, framebuffer);
}

static char* MosaicReplaceAllOwned(char* source, const char* needle, const char* replacement) {
    if (source == NULL || needle == NULL || replacement == NULL || needle[0] == '\0') return source;
    size_t count = 0;
    const size_t needleLength = strlen(needle);
    const size_t replacementLength = strlen(replacement);
    for (const char* cursor = source; (cursor = strstr(cursor, needle)) != NULL;
         cursor += needleLength) {
        ++count;
    }
    if (count == 0) return source;

    const size_t sourceLength = strlen(source);
    const size_t resultLength =
        sourceLength + count * replacementLength - count * needleLength;
    char* result = (char*)malloc(resultLength + 1);
    if (result == NULL) return source;

    const char* input = source;
    char* output = result;
    const char* match;
    while ((match = strstr(input, needle)) != NULL) {
        const size_t prefixLength = (size_t)(match - input);
        memcpy(output, input, prefixLength);
        output += prefixLength;
        memcpy(output, replacement, replacementLength);
        output += replacementLength;
        input = match + needleLength;
    }
    strcpy(output, input);
    free(source);
    return result;
}

static char* MosaicTranslateGLSLSource(const char* source) {
    if (source == NULL) return NULL;
    const char* marker = strstr(source, "#version");
    if (marker == NULL) return NULL;
    const char* version = marker + strlen("#version");
    while (*version == ' ' || *version == '\t') ++version;
    const BOOL legacy120 = strncmp(version, "120", 3) == 0;
    if ((!legacy120 && strncmp(version, "150", 3) != 0 && strncmp(version, "330", 3) != 0) ||
        (version[3] != '\0' && version[3] != ' ' && version[3] != '\t' &&
         version[3] != '\r' && version[3] != '\n')) return NULL;

    const char* lineEnd = strchr(marker, '\n');
    const size_t sourceLength = strlen(source);
    const size_t bodyOffset = lineEnd == NULL ? sourceLength : (size_t)(lineEnd - source) + 1;
    const size_t prefixLength = (size_t)(marker - source);
    const BOOL fragment120 = legacy120 &&
        (strstr(source + bodyOffset, "gl_FragColor") != NULL ||
         strstr(source + bodyOffset, "gl_FragData[0]") != NULL);
    const char* replacement = fragment120
        ? "#version 300 es\n"
          "precision highp float;\n"
          "precision highp int;\n"
          "out vec4 mosaic_FragColor;\n"
        : "#version 300 es\n"
          "precision highp float;\n"
          "precision highp int;\n";
    const size_t replacementLength = strlen(replacement);
    const size_t bodyLength = sourceLength - bodyOffset;
    char* translated = (char*)malloc(prefixLength + replacementLength + bodyLength + 1);
    if (translated == NULL) return NULL;
    memcpy(translated, source, prefixLength);
    memcpy(translated + prefixLength, replacement, replacementLength);
    memcpy(translated + prefixLength + replacementLength, source + bodyOffset, bodyLength);
    translated[prefixLength + replacementLength + bodyLength] = '\0';

    if (legacy120) {
        translated = MosaicReplaceAllOwned(translated, "attribute ", "in ");
        translated = MosaicReplaceAllOwned(
            translated, "varying ", fragment120 ? "in " : "out ");
        translated = MosaicReplaceAllOwned(translated, "texture2D(", "texture(");
        translated = MosaicReplaceAllOwned(translated, "textureCube(", "texture(");
        translated = MosaicReplaceAllOwned(
            translated, "gl_FragData[0]", "mosaic_FragColor");
        translated = MosaicReplaceAllOwned(
            translated, "gl_FragColor", "mosaic_FragColor");
        static BOOL loggedVertex120 = NO;
        static BOOL loggedFragment120 = NO;
        BOOL* logged = fragment120 ? &loggedFragment120 : &loggedVertex120;
        if (!*logged) {
            *logged = YES;
            MosaicTraceGL("translated GLSL 120 %s shader to GLES 300",
                          fragment120 ? "fragment" : "vertex");
        }
    }
    return translated;
}

__attribute__((visibility("default")))
void MosaicOpenGLShaderSource(GLuint shader, GLsizei count, const char* const* strings,
                              const GLint* lengths) {
    typedef void (*MosaicProc)(GLuint, GLsizei, const char* const*, const GLint*);
    MosaicProc proc = (MosaicProc)MosaicOpenGLESResolve("glShaderSource");
    if (proc == NULL || strings == NULL || count <= 0) return;
    const char** translated = (const char**)calloc((size_t)count, sizeof(char*));
    char** owned = (char**)calloc((size_t)count, sizeof(char*));
    if (translated == NULL || owned == NULL) {
        free(translated);
        free(owned);
        proc(shader, count, strings, lengths);
        return;
    }
    for (GLsizei index = 0; index < count; ++index) {
        const char* source = strings[index] ?: "";
        char* copy = MosaicTranslateGLSLSource(source);
        if (copy == NULL) {
            translated[index] = source;
            continue;
        }
        translated[index] = copy;
        owned[index] = copy;
    }
    proc(shader, count, translated, NULL);
    for (GLsizei index = 0; index < count; ++index) free(owned[index]);
    free(owned);
    free(translated);
}

__attribute__((visibility("default")))
void glShaderSource(GLuint shader, GLsizei count, const char* const* strings,
                    const GLint* lengths) {
    MosaicOpenGLShaderSource(shader, count, strings, lengths);
}

#undef MOSAIC_FORWARD_VOID
#undef MOSAIC_FORWARD_RET
#undef MOSAIC_GL_DIRECT_VOID
#undef MOSAIC_GL_DIRECT_RET

#pragma clang diagnostic pop

#define MOSAIC_STUB_CONSTANT(name) \
    __attribute__((visibility("default"))) const void* name = NULL

MOSAIC_STUB_CONSTANT(kTISPropertyInputSourceID);
MOSAIC_STUB_CONSTANT(kTISPropertyUnicodeKeyLayoutData);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionDeviceModelKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionDeviceRevisionKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionDeviceVendorKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMatchVolumeMountable);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMediaBSDNameKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMediaRemovableKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMediaSizeKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionVolumeNameKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionVolumePathKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionVolumeUUIDKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionWatchVolumePath);
MOSAIC_STUB_CONSTANT(kODAttributeTypeAllAttributes);
MOSAIC_STUB_CONSTANT(kODAttributeTypeAltSecurityIdentities);
MOSAIC_STUB_CONSTANT(kODAttributeTypeMetaRecordName);
MOSAIC_STUB_CONSTANT(kODAttributeTypeRecordName);
MOSAIC_STUB_CONSTANT(kODAttributeTypeStandardOnly);
MOSAIC_STUB_CONSTANT(kODAttributeTypeUniqueID);
MOSAIC_STUB_CONSTANT(kODRecordTypeGroups);
MOSAIC_STUB_CONSTANT(kODRecordTypeUsers);
MOSAIC_STUB_CONSTANT(kSMDomainSystemLaunchd);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoBoundingRect);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoContentRect);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoContentScale);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoDirtyRects);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoPresenterOverlayContentRect);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoScaleFactor);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoStatus);


// FSEvents is unavailable to an iOS-hosted macOS guest. Flutter only requires
// flush as a lifecycle synchronization point; the surrounding stream methods
// already degrade to inert MC fallbacks, so preserve the ABI and return.
__attribute__((used, visibility("default")))
void FSEventStreamFlushSync(void* stream) {
    (void)stream;
}

// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* AECreateAppleEvent(void) { return 0; }
__attribute__((used, visibility("default"))) void* AECreateDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEDisposeDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEGetParamDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEInstallEventHandler(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEPutParamDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AERemoveEventHandler(void) { return 0; }
__attribute__((used, visibility("default"))) void* AESendMessage(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamGetLatestEventId(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamInvalidatete(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamRelease(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamSetDispatchQueue(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamStart(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamStop(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventsGetCurrentEventId(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSOpenFromURLSpec(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSRegisterURL(void) { return 0; }
__attribute__((used, visibility("default"))) int32_t LSSetDefaultHandlerForURLScheme(CFStringRef inURLScheme, CFStringRef inHandlerBundleID) {
    (void)inURLScheme;
    (void)inHandlerBundleID;
    return 0;
}
__attribute__((used, visibility("default"))) void* LSSharedFileListCopySnapshot(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListInsertItemURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemCopyProperty(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemCopyResolvedURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemRemove(void) { return 0; }
__attribute__((used, visibility("default"))) void* MDItemCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* MDItemSetAttribute(void) { return 0; }
__attribute__((used, visibility("default"))) void* UCKeyTranslate(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_compile_string(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_create_params(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_free_params(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_free_profile(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_set_param(void) { return 0; }
/* ---- costanti stub (generate) ---- */
__attribute__((used, visibility("default"))) void* const _CSCheckFixDisable = 0;
__attribute__((used, visibility("default"))) void* const _LSSetApplicationLaunchServicesServerConnectionStatus = 0;
__attribute__((used, visibility("default"))) void* const _kLSOpenOptionBackgroundLaunchKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineDataURLKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineOriginURLKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeOtherDownload = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeWebDownload = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListItemLast = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListLoginItemHidden = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListSessionLoginItems = 0;
__attribute__((used, visibility("default"))) void* const kMDItemWhereFroms = 0;
// ===== GENERATED-STUB-BLOCK-END =====