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