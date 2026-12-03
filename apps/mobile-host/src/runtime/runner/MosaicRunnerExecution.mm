/*
 * Mosaic — isolated runner execution.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Changelog:
 * - 2026-08-31 — do not treat Control Center / screenshot inactivity as a lost runner heartbeat.
 */
#import "MosaicLaunchInternal.h"

#import <TargetConditionals.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#include <stdatomic.h>
#endif

#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRunnerTransport.h"
#import "MosaicControlPlaneIO.h"
#import "MosaicLocalization.h"
#import "MosaicSandboxPermissionBroker.h"
#import "MosaicSandboxPermissions.h"

#if MOSAIC_ENABLE_STIKJIT
extern "C" int32_t mosaic_stikjit_enable_for_process(
    int32_t targetPID, const char* pairingPath,
    const char* armedMarkerPath, const char* resultMarkerPath);
#endif

#if TARGET_OS_IOS

static atomic_bool gMosaicHostForegroundActive = true;

static void MosaicNoteHostForegroundActive(BOOL active) {
    atomic_store(&gMosaicHostForegroundActive, active);
}

static BOOL MosaicHostForegroundActive(void) {
    return atomic_load(&gMosaicHostForegroundActive);
}

static void MosaicInstallHostForegroundObserver(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
        NSOperationQueue* mainQueue = NSOperationQueue.mainQueue;
        [center addObserverForName:UIApplicationWillResignActiveNotification
                            object:nil queue:mainQueue
                        usingBlock:^(NSNotification*) { MosaicNoteHostForegroundActive(NO); }];
        [center addObserverForName:UIApplicationDidEnterBackgroundNotification
                            object:nil queue:mainQueue
                        usingBlock:^(NSNotification*) { MosaicNoteHostForegroundActive(NO); }];
        [center addObserverForName:UISceneWillDeactivateNotification
                            object:nil queue:mainQueue
                        usingBlock:^(NSNotification*) { MosaicNoteHostForegroundActive(NO); }];
        [center addObserverForName:UIApplicationDidBecomeActiveNotification
                            object:nil queue:mainQueue
                        usingBlock:^(NSNotification*) { MosaicNoteHostForegroundActive(YES); }];
        [center addObserverForName:UISceneDidActivateNotification
                            object:nil queue:mainQueue
                        usingBlock:^(NSNotification*) { MosaicNoteHostForegroundActive(YES); }];
    });
}

@interface NSExtension : NSObject
+ (nullable instancetype)extensionWithIdentifier:(NSString*)identifier
                                            error:(NSError**)error;
- (nullable NSUUID*)beginExtensionRequestWithInputItems:(NSArray*)inputItems
                                                   error:(NSError**)error;
@end

namespace {

NSBundle* EmbeddedRunnerBundle(NSString* identifier) {
    NSString* pluginsPath = NSBundle.mainBundle.builtInPlugInsPath;
    NSArray<NSString*>* entries = pluginsPath.length > 0
        ? [NSFileManager.defaultManager contentsOfDirectoryAtPath:pluginsPath error:nil] : @[];
    for (NSString* entry in entries) {
        if (![entry.pathExtension.lowercaseString isEqualToString:@"appex"]) continue;
        NSBundle* bundle = [NSBundle bundleWithPath:[pluginsPath stringByAppendingPathComponent:entry]];
        if ([bundle.bundleIdentifier isEqualToString:identifier]) return bundle;
    }
    return nil;
}

dispatch_queue_t MosaicStikJITQueue() {
    static dispatch_queue_t queue;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        queue = dispatch_queue_create("dev.mosaic.stikjit.serial", DISPATCH_QUEUE_SERIAL);
    });
    return queue;
}

BOOL SafeEnvironmentToken(const char* raw, NSString** output) {
    if (raw == nullptr || raw[0] == '\0' || output == nullptr) return NO;
    NSString* value = [NSString stringWithUTF8String:raw];
    if (value.length == 0) return NO;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    if ([value rangeOfCharacterFromSet:allowed.invertedSet].location != NSNotFound) return NO;
    *output = value;
    return YES;
}

BOOL SafeGuestExecutableIdentity(id raw, NSString** output) {
    if (![raw isKindOfClass:NSString.class] || output == nullptr) return NO;
    NSString* value = (NSString*)raw;
    if (value.length == 0 || value.length > 4096 || ![value hasPrefix:@"/"]) return NO;
    if ([value rangeOfString:@"\0"].location != NSNotFound) return NO;
    for (NSString* component in value.pathComponents) {
        if ([component isEqualToString:@".."] || [component isEqualToString:@"."]) return NO;
    }
    NSString* standardized = value.stringByStandardizingPath;
    if (standardized.length == 0 || ![standardized hasPrefix:@"/"]) return NO;
    *output = standardized;
    return YES;
}

BOOL SafeSandboxEntryID(id raw, NSString** output) {
    if (![raw isKindOfClass:NSString.class] || output == nullptr) return NO;
    NSString* value = (NSString*)raw;
    if (value.length == 0 || value.length > 160) return NO;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    if ([value rangeOfCharacterFromSet:allowed.invertedSet].location != NSNotFound) return NO;
    *output = value;
    return YES;
}

NSArray<NSDictionary<NSString*, NSString*>*>* PrecompiledSandboxCapabilities(
    MOSAICSandboxPermissionStore* store, NSString* bundleIdentifier) {
    if (store == nil || bundleIdentifier.length == 0) return @[];
    static NSSet<NSString*>* operations;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        // Executable-code permissions intentionally remain brokered one operation
        // at a time. Writable storage must never acquire ambient W+X authority.
        operations = [NSSet setWithArray:@[
            @"read", @"metadata", @"write", @"create", @"mkdir", @"chmod"
        ]];
    });
    NSMutableArray* result = [NSMutableArray array];
    for (MOSAICSandboxPermissionRule* rule in
         [store persistentRulesForBundleIdentifier:bundleIdentifier]) {
        if (!rule.allowed || ![operations containsObject:rule.operation] ||
            rule.resource.length == 0 || rule.resource.length > 4096 ||
            ![rule.resource hasPrefix:@"/"]) continue;
        [result addObject:@{
            @"operation": rule.operation,
            @"resource": rule.resource,
            @"scope": MOSAICSandboxResourceScopeName(rule.resourceScope),
        }];
        if (result.count >= 128) break; // overflow safely falls back to the broker.
    }
    return result;
}

void ProcessSandboxPermissions(NSURL* directory,
                               NSString* bundleIdentifier,
                               NSString* applicationName,
                               NSString* transportID,
                               NSUInteger slot,
                               uint64_t generation) {
    if (directory == nil || bundleIdentifier.length == 0 || transportID.length == 0) return;
    [[MOSAICSandboxPermissionBroker sharedBroker]
        processRequestsInDirectory:directory
        bundleIdentifier:bundleIdentifier
        applicationName:applicationName ?: bundleIdentifier
        transportID:transportID runnerSlot:slot runnerGeneration:generation];
}

void ClearSandboxSession(NSString* transportID) {
    [[MOSAICSandboxPermissionBroker sharedBroker]
        clearSessionPermissionsForTransportID:transportID];
}

constexpr NSUInteger kRunnerOutputCarryLimit = 64 * 1024;
constexpr size_t kRunnerOutputReadChunk = 16 * 1024;
constexpr size_t kRunnerOutputReadBudget = 256 * 1024;

struct ScopedRunnerFD {
    int fd = -1;
    ~ScopedRunnerFD() { if (fd >= 0) close(fd); }
    void reset(int replacement = -1) {
        if (fd >= 0) close(fd);
        fd = replacement;
    }
};

int OpenRunnerDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == nullptr || name[0] == '\0') return -1;
    int fd = openat(parentFD, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st = {};
    if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)) {
        close(fd);
        return -1;
    }
    return fd;
}

int OpenRunnerOutputFD(NSURL* groupURL, NSString* requestID) {
    if (groupURL == nil || requestID.length == 0 || requestID.length > 160) return -1;
    int groupFD = open(groupURL.fileSystemRepresentation,
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groupFD < 0) return -1;
    int runnerFD = OpenRunnerDirectoryAt(groupFD, "MosaicRunner");
    close(groupFD);
    if (runnerFD < 0) return -1;
    int outputFD = OpenRunnerDirectoryAt(runnerFD, "output");
    close(runnerFD);
    if (outputFD < 0) return -1;

    NSString* fileName = [requestID stringByAppendingString:@".log"];
    int fd = openat(outputFD, fileName.UTF8String, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    close(outputFD);
    if (fd < 0) return -1;
    struct stat st = {};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(fd);
        return -1;
    }
    return fd;
}

void DeliverOutputFragment(NSData* data,
                           BOOL* sawFatalSignal,
                           void (^outputHandler)(NSString* line)) {
    if (data.length == 0) return;
    NSString* line = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (line == nil) line = [[NSString alloc] initWithData:data encoding:NSISOLatin1StringEncoding];
    if ([line hasSuffix:@"\r"]) line = [line substringToIndex:line.length - 1];
    if (line.length == 0) return;
    if (sawFatalSignal != nullptr &&
        [line rangeOfString:@"[MosaicRunner] guest fatal signal:"].location != NSNotFound) {
        *sawFatalSignal = YES;
    }
    if (outputHandler != nil) outputHandler(line);
}

void DeliverCompleteOutputLines(NSData* delta,
                                NSMutableData* carry,
                                BOOL* sawFatalSignal,
                                void (^outputHandler)(NSString* line)) {
    if (delta.length == 0 || carry == nil) return;
    [carry appendData:delta];
    NSUInteger consumed = 0;
    const uint8_t* bytes = static_cast<const uint8_t*>(carry.bytes);
    for (NSUInteger index = 0; index < carry.length; ++index) {
        if (bytes[index] != '\n') continue;
        DeliverOutputFragment([carry subdataWithRange:NSMakeRange(consumed, index - consumed)],
                              sawFatalSignal, outputHandler);
        consumed = index + 1;
    }
    if (consumed > 0)
        [carry replaceBytesInRange:NSMakeRange(0, consumed) withBytes:nullptr length:0];

    while (carry.length > kRunnerOutputCarryLimit) {
        NSData* fragment = [carry subdataWithRange:NSMakeRange(0, kRunnerOutputCarryLimit)];
        [carry replaceBytesInRange:NSMakeRange(0, kRunnerOutputCarryLimit) withBytes:nullptr length:0];
        DeliverOutputFragment(fragment, sawFatalSignal, outputHandler);
    }
}

void ReadRunnerOutputDelta(int fd,
                           off_t* offset,
                           NSMutableData* carry,
                           BOOL* sawFatalSignal,
                           void (^outputHandler)(NSString* line)) {
    if (fd < 0 || offset == nullptr) return;
    size_t consumed = 0;
    uint8_t buffer[kRunnerOutputReadChunk];
    while (consumed < kRunnerOutputReadBudget) {
        size_t request = sizeof(buffer);
        if (request > kRunnerOutputReadBudget - consumed)
            request = kRunnerOutputReadBudget - consumed;
        ssize_t count = pread(fd, buffer, request, *offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        *offset += count;
        consumed += static_cast<size_t>(count);
        DeliverCompleteOutputLines([NSData dataWithBytes:buffer length:static_cast<NSUInteger>(count)],
                                   carry, sawFatalSignal, outputHandler);
    }
}

}  // namespace

void MOSAICRecycleRunnerLease(MOSAICRunnerLease* lease,
                              void (^outputHandler)(NSString* line)) {
    if (lease == nil) return;
    [[MOSAICRunnerSlotCoordinator sharedCoordinator] releaseLease:lease completion:^(NSError* error) {
        if (error != nil && outputHandler != nil) {
            outputHandler([NSString stringWithFormat:
                @"[MosaicRunner] sanitizzazione Slot%lu generation %llu fallita: %@",
                (unsigned long)lease.slotIndex,
                (unsigned long long)lease.generation,
                error.localizedDescription]);
        }
    }];
}

void MOSAICQuarantineRunnerLease(MOSAICRunnerLease* lease,
                                 void (^outputHandler)(NSString* line),
                                 NSString* reason) {
    if (lease == nil) return;
    [[MOSAICRunnerSlotCoordinator sharedCoordinator] quarantineLease:lease];
    if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"[MosaicRunner] Slot%lu generation %llu in quarantena: %@",
            (unsigned long)lease.slotIndex,
            (unsigned long long)lease.generation,
            reason ?: @"terminazione non confermata"]);
    }
}

MOSAICGuestLaunchResult* MOSAICLaunchPreparedGuestInRunner(
    MOSAICPreparedGuestBundle* preparedBundle,
    MOSAICRunnerLease* lease,
    NSArray<NSString*>* guestArguments,
    NSDictionary<NSString*, id>* launchOptions,
    NSDate* startedAt,
    void (^outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
#if TARGET_OS_IOS
    MosaicInstallHostForegroundObserver();
#endif
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:lease.appGroupIdentifier];
    if (groupURL == nil) {
        result.title = MOSAICL(@"runtime.runner.aot_runner_unavailable");
        result.message = @"The runner slot container is not accessible.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSString* requestID = MOSAICRunnerTransportKey(lease.slotIndex, lease.generation);
    NSURL* requestDirectory = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/requests" isDirectory:YES]
        URLByAppendingPathComponent:requestID isDirectory:YES];
    NSURL* permissionDirectory = [requestDirectory
        URLByAppendingPathComponent:@"permissions" isDirectory:YES];
    NSURL* responseDirectory = [groupURL URLByAppendingPathComponent:@"MosaicRunner/responses" isDirectory:YES];
    NSString* responseFileName = [requestID stringByAppendingString:@".plist"];
    NSURL* responseURL = [responseDirectory URLByAppendingPathComponent:responseFileName];
    void (^commandBrokerPollHandler)(NSURL*, NSString*) = nil;
    id rawCommandBrokerPollHandler = launchOptions[@"commandBrokerPollHandler"];
    if (rawCommandBrokerPollHandler != nil)
        commandBrokerPollHandler = [rawCommandBrokerPollHandler copy];

    NSError* error = nil;
    if (![fileManager createDirectoryAtURL:requestDirectory withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![fileManager createDirectoryAtURL:permissionDirectory withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![fileManager createDirectoryAtURL:responseDirectory withIntermediateDirectories:YES attributes:nil error:&error]) {
        result.title = MOSAICL(@"runtime.runner.runner_preparation_failed");
        result.message = error.localizedDescription ?: @"Transport slot creation failed.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSBundle* pluginBundle = EmbeddedRunnerBundle(lease.extensionIdentifier);
    if (pluginBundle == nil || ![pluginBundle.bundleIdentifier isEqualToString:lease.extensionIdentifier]) {
        result.title = MOSAICL(@"runtime.runner.aot_runner_not_installed");
        result.message = [NSString stringWithFormat:@"Runner Slot%lu (%@) is not present in the mobile bundle.",
            (unsigned long)lease.slotIndex, lease.extensionIdentifier];
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSExtension* extension = [NSExtension extensionWithIdentifier:lease.extensionIdentifier error:&error];
    if (extension == nil) {
        result.title = MOSAICL(@"runtime.runner.aot_runner_unavailable");
        result.message = error.localizedDescription ?: @"Unable to open the slot extension.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSBundle* guestBundle = [NSBundle bundleWithURL:preparedBundle.bundleURL];
    NSString* guestBundleIdentifier = guestBundle.bundleIdentifier;
    if (guestBundleIdentifier.length == 0) guestBundleIdentifier = preparedBundle.cacheKey;
    NSString* guestApplicationName = [guestBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"];
    if (guestApplicationName.length == 0)
        guestApplicationName = [guestBundle objectForInfoDictionaryKey:@"CFBundleName"];
    if (guestApplicationName.length == 0)
        guestApplicationName = preparedBundle.bundleURL.lastPathComponent.stringByDeletingPathExtension;

    MOSAICSandboxPermissionStore* sandboxStore = MOSAICSandboxPermissionStore.sharedStore;
    MOSAICSandboxEnforcementMode sandboxMode =
        [sandboxStore effectiveModeForBundleIdentifier:guestBundleIdentifier];
    MOSAICSandboxViolationAction sandboxViolationAction = sandboxStore.violationAction;
    const BOOL sandboxBrokerActive = sandboxMode == MOSAICSandboxEnforcementModeCompatible ||
        sandboxMode == MOSAICSandboxEnforcementModeStrict;
    NSString* sandboxEntryID = nil;
    (void)SafeSandboxEntryID(launchOptions[@"sandboxEntryID"], &sandboxEntryID);
    NSString* sandboxPermissionIdentity = sandboxEntryID.length > 0
        ? sandboxEntryID : guestBundleIdentifier;
    NSArray<NSDictionary<NSString*, NSString*>*>* precompiledCapabilities =
        PrecompiledSandboxCapabilities(sandboxStore, sandboxPermissionIdentity);

    NSExtensionItem* item = [[NSExtensionItem alloc] init];
    NSMutableDictionary* requestInfo = [@{
        @"requestID" : requestID,
        @"runnerSlot" : @(lease.slotIndex),
        @"runnerGeneration" : @(lease.generation),
        @"guestBundlePath" : preparedBundle.bundleURL.path,
        @"bundleCacheKey" : preparedBundle.cacheKey,
        @"executableRelativePath" : preparedBundle.executableRelativePath,
        @"guestArguments" : guestArguments ?: @[],
        @"sandboxMode" : MOSAICSandboxModeName(sandboxMode),
        @"sandboxViolationAction" : MOSAICSandboxViolationActionName(sandboxViolationAction),
        @"sandboxBundleIdentifier" : guestBundleIdentifier,
    } mutableCopy];
    if (sandboxEntryID.length > 0) requestInfo[@"sandboxEntryID"] = sandboxEntryID;
    requestInfo[@"sandboxPermissionIdentity"] = sandboxPermissionIdentity;
    if (precompiledCapabilities.count > 0)
        requestInfo[@"sandboxCapabilities"] = precompiledCapabilities;
    NSDictionary* terminal = [launchOptions[@"terminal"] isKindOfClass:NSDictionary.class]
        ? launchOptions[@"terminal"] : nil;
    if (terminal != nil) {
        NSNumber* columns = [terminal[@"columns"] isKindOfClass:NSNumber.class] ? terminal[@"columns"] : nil;
        NSNumber* rows = [terminal[@"rows"] isKindOfClass:NSNumber.class] ? terminal[@"rows"] : nil;
        const NSInteger cols = columns.integerValue;
        const NSInteger lines = rows.integerValue;
        if (cols >= 1 && cols <= 1000 && lines >= 1 && lines <= 1000) {
            requestInfo[@"terminal"] = @{ @"columns": @(cols), @"rows": @(lines) };
        }
    }

    NSString* guestExecutableIdentity = nil;
    if (SafeGuestExecutableIdentity(launchOptions[@"guestExecutableIdentity"], &guestExecutableIdentity)) {
        requestInfo[@"guestExecutableIdentity"] = guestExecutableIdentity;
    }

    NSMutableDictionary* guestEnvironment = [NSMutableDictionary dictionary];
    NSString* token = nil;
    if (SafeEnvironmentToken(getenv("MOSAIC_AUTOTEST_QT_PLATFORM"), &token))
        guestEnvironment[@"QT_QPA_PLATFORM"] = token;
    token = nil;
    if (SafeEnvironmentToken(getenv("MOSAIC_AUTOTEST_QT_STYLE"), &token))
        guestEnvironment[@"QT_STYLE_OVERRIDE"] = token;
    if (guestEnvironment.count > 0) requestInfo[@"guestEnvironment"] = guestEnvironment;
    // Never request JIT for normal App Extension guest execution. The runner
    // path is intentionally file-backed/AOT; JIT remains an explicit diagnostic
    // facility and must be opted into separately by the dedicated test harness.
    const BOOL jitProbeRequested =
        getenv("MOSAIC_ENABLE_APPEX_JIT_DIAGNOSTIC") != NULL &&
        getenv("MOSAIC_AUTOTEST_JIT_PROBE") != NULL;
    const BOOL jitExternalRelay = jitProbeRequested &&
        getenv("MOSAIC_AUTOTEST_JIT_EXTERNAL_RELAY") != NULL;
    if (jitProbeRequested) {
        requestInfo[@"jitProbe"] = @YES;
        requestInfo[@"jitDiagnosticAllowed"] = @YES;
    }
    if (jitExternalRelay) requestInfo[@"jitRelay"] = @"external";

    item.userInfo = requestInfo;
    NSUUID* request = [extension beginExtensionRequestWithInputItems:@[item] error:&error];
    if (request == nil) {
        result.title = MOSAICL(@"runtime.runner.runner_launch_failed");
        result.message = error.localizedDescription ?: @"The NSExtension request failed.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }
    result.inputKey = requestID;

    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:180.0];
    NSDictionary* response = nil;
    NSDictionary* lastProgress = nil;
    NSString* lastPhase = nil;
    NSDate* runningSince = nil;
    off_t outputOffset = 0;
    ScopedRunnerFD outputFile;
    NSMutableData* outputCarry = [NSMutableData data];
    BOOL sawFatalSignal = NO;
    BOOL jitActivationStarted = NO;

    while ([deadline timeIntervalSinceNow] > 0.0) {
        if (commandBrokerPollHandler != nil) commandBrokerPollHandler(requestDirectory, requestID);
        if (sandboxBrokerActive) {
            ProcessSandboxPermissions(permissionDirectory, sandboxPermissionIdentity,
                guestApplicationName, requestID, lease.slotIndex, lease.generation);
        }
        if (outputFile.fd < 0) outputFile.reset(OpenRunnerOutputFD(groupURL, requestID));
        ReadRunnerOutputDelta(outputFile.fd, &outputOffset, outputCarry, &sawFatalSignal, outputHandler);
        response = MOSAICReadControlPlist(responseDirectory, responseFileName, 1024 * 1024);

        if (sawFatalSignal && (response == nil || [response[@"state"] isEqualToString:@"progress"])) {
            result.inputKey = requestID;
            result.ran = NO;
            result.title = MOSAICL(@"runtime.runner.guest_crash_detected");
            result.message = @"The runner recorded a fatal signal; output was captured before slot sanitization.";
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            [fileManager removeItemAtURL:responseURL error:nil];
            ClearSandboxSession(requestID);
            [fileManager removeItemAtURL:requestDirectory error:nil];
            MOSAICRecycleRunnerLease(lease, outputHandler);
            return result;
        }

        if (response != nil) {
            NSString* state = response[@"state"];
            if (![state isEqualToString:@"progress"]) break;
            lastProgress = response;
            NSString* phase = response[@"phase"];
            if (jitProbeRequested && !jitExternalRelay &&
                [phase isEqualToString:@"jit-wait"] && !jitActivationStarted) {
                NSNumber* runnerPID = response[@"runnerPID"];
                if (runnerPID.intValue > 0) {
                    jitActivationStarted = YES;
                    NSURL* armedURL = [requestDirectory URLByAppendingPathComponent:@"jit-armed"];
                    NSURL* jitResultURL = [requestDirectory URLByAppendingPathComponent:@"jit-result"];
                    [fileManager removeItemAtURL:armedURL error:nil];
                    [fileManager removeItemAtURL:jitResultURL error:nil];
#if MOSAIC_ENABLE_STIKJIT
                    NSString* pairingPath = [NSHomeDirectory()
                        stringByAppendingPathComponent:@"Documents/StikJIT/pairingFile.plist"];
                    if (![fileManager fileExistsAtPath:pairingPath]) {
                        [@"error: pairing file missing\n" writeToURL:jitResultURL
                            atomically:YES encoding:NSUTF8StringEncoding error:nil];
                    } else {
                        const int32_t targetPID = runnerPID.intValue;
                        if (outputHandler != nil) {
                            outputHandler([NSString stringWithFormat:
                                @"[MosaicJIT] attivazione StikJIT per Runner PID %d…", targetPID]);
                        }
                        NSString* armedPath = armedURL.path;
                        NSString* resultPath = jitResultURL.path;
                        dispatch_async(MosaicStikJITQueue(), ^{
                            const int32_t status = mosaic_stikjit_enable_for_process(
                                targetPID, pairingPath.UTF8String, armedPath.UTF8String, resultPath.UTF8String);
                            if (outputHandler != nil) {
                                outputHandler([NSString stringWithFormat:
                                    @"[MosaicJIT] sessione PID %d terminata con stato %d", targetPID, status]);
                            }
                        });
                    }
#else
                    [@"error: StikJIT support is disabled in this build\n"
                        writeToURL:jitResultURL atomically:YES
                        encoding:NSUTF8StringEncoding error:nil];
#endif
                }
            }
            if (![phase isEqualToString:lastPhase]) {
                lastPhase = phase;
                if (![phase isEqualToString:@"running"] && outputHandler != nil &&
                    [response[@"message"] length] > 0) outputHandler(response[@"message"]);
            }

            if (terminal != nil && [phase isEqualToString:@"terminal-ready"]) {
                result.ran = YES;
                result.remainsRunning = YES;
                result.title = @"Terminale guest pronto";
                result.message = @"PTY generation-bound pronto per il collegamento frontend.";
                result.duration = [response[@"duration"] doubleValue];

                MOSAICRunnerLease* tailLease = [lease copy];
                const off_t initialOutputOffset = outputOffset;
                const int tailFD = outputFile.fd >= 0 ? dup(outputFile.fd) : OpenRunnerOutputFD(groupURL, requestID);
                dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                    off_t tailOffset = initialOutputOffset;
                    NSDate* streamDeadline = [NSDate dateWithTimeIntervalSinceNow:6.0 * 3600.0];
                    BOOL finalized = NO;
                    while ([streamDeadline timeIntervalSinceNow] > 0.0) {
                        if (commandBrokerPollHandler != nil) commandBrokerPollHandler(requestDirectory, requestID);
                        if (sandboxBrokerActive) {
                            ProcessSandboxPermissions(permissionDirectory, sandboxPermissionIdentity,
                                guestApplicationName, requestID, tailLease.slotIndex, tailLease.generation);
                        }
                        ReadRunnerOutputDelta(tailFD, &tailOffset, outputCarry, nullptr, outputHandler);
                        NSDictionary* state = MOSAICReadControlPlist(responseDirectory, responseFileName, 1024 * 1024);
                        if (state != nil && ![state[@"state"] isEqualToString:@"progress"]) {
                            NSNumber* terminalSlot = state[@"runnerSlot"];
                            NSNumber* terminalGeneration = state[@"runnerGeneration"];
                            BOOL identityMatches = terminalSlot != nil && terminalGeneration != nil &&
                                terminalSlot.unsignedIntegerValue == tailLease.slotIndex &&
                                terminalGeneration.unsignedLongLongValue == tailLease.generation;
                            MOSAICGuestLaunchResult* terminalResult = [[MOSAICGuestLaunchResult alloc] init];
                            terminalResult.inputKey = requestID;
                            terminalResult.ran = identityMatches && [state[@"state"] isEqualToString:@"completed"];
                            terminalResult.title = identityMatches ? (state[@"title"] ?: @"Guest terminato") : @"Runner Response Discarded";
                            terminalResult.message = identityMatches ? (state[@"message"] ?: @"") : @"Identità terminale non valida.";
                            terminalResult.duration = [state[@"duration"] doubleValue];
                            terminalResult.exitCode = [state[@"exitCode"] integerValue];
                            if (terminationHandler != nil) terminationHandler(terminalResult);
                            finalized = YES;
                            NSURL* consumedURL = [requestDirectory URLByAppendingPathComponent:@"terminal-consumed"];
                            NSDate* consumeDeadline = [NSDate dateWithTimeIntervalSinceNow:2.0];
                            while (![fileManager fileExistsAtPath:consumedURL.path] &&
                                   [consumeDeadline timeIntervalSinceNow] > 0.0) {
                                [NSThread sleepForTimeInterval:0.01];
                            }
                            if (identityMatches) MOSAICRecycleRunnerLease(tailLease, outputHandler);
                            else MOSAICQuarantineRunnerLease(tailLease, outputHandler, @"risposta terminale con identità non valida");
                            break;
                        }
                        [NSThread sleepForTimeInterval:0.05];
                    }
                    if (tailFD >= 0) close(tailFD);
                    [fileManager removeItemAtURL:responseURL error:nil];
                    ClearSandboxSession(requestID);
                    [fileManager removeItemAtURL:requestDirectory error:nil];
                    if (!finalized) {
                        MOSAICGuestLaunchResult* terminalResult = [[MOSAICGuestLaunchResult alloc] init];
                        terminalResult.inputKey = requestID;
                        terminalResult.ran = NO;
                        terminalResult.title = MOSAICL(@"runtime.runner.runner_supervision_timed_out");
                        terminalResult.message = @"Il terminale guest non ha prodotto una terminazione autorevole.";
                        if (terminationHandler != nil) terminationHandler(terminalResult);
                        MOSAICQuarantineRunnerLease(tailLease, outputHandler, @"finestra terminale scaduta");
                    }
                });
                return result;
            }

            if ([phase isEqualToString:@"running"]) {
                if (runningSince == nil) runningSince = [NSDate date];
                if (-[runningSince timeIntervalSinceNow] >= preparedBundle.startupGracePeriod) {
                    result.ran = YES;
                    result.remainsRunning = YES;
                    result.title = MOSAICL(@"runtime.runner.guest_launched");
                    result.message = [NSString stringWithFormat:
                        @"Entry point attivo in Runner Slot%lu generation %llu.",
                        (unsigned long)lease.slotIndex,
                        (unsigned long long)lease.generation];
                    NSNumber* runnerDuration = response[@"duration"];
                    result.duration = runnerDuration != nil ? runnerDuration.doubleValue
                        : [[NSDate date] timeIntervalSinceDate:startedAt];

                    MOSAICRunnerLease* tailLease = [lease copy];
                    const off_t initialOutputOffset = outputOffset;
                    const int tailFD = outputFile.fd >= 0 ? dup(outputFile.fd) : OpenRunnerOutputFD(groupURL, requestID);
                    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                        off_t tailOffset = initialOutputOffset;

                        NSDate* streamDeadline = [NSDate dateWithTimeIntervalSinceNow:6.0 * 3600.0];
                        NSDate* lastGrowth = [NSDate date];
                        BOOL finalized = NO;
                        while ([streamDeadline timeIntervalSinceNow] > 0.0) {
                            if (commandBrokerPollHandler != nil) commandBrokerPollHandler(requestDirectory, requestID);
                            if (sandboxBrokerActive) {
                                ProcessSandboxPermissions(permissionDirectory, sandboxPermissionIdentity,
                                    guestApplicationName, requestID, tailLease.slotIndex, tailLease.generation);
                            }
#if TARGET_OS_IOS
                            if (!MosaicHostForegroundActive()) {
                                lastGrowth = [NSDate date];
                                [NSThread sleepForTimeInterval:0.50];
                                continue;
                            }
#endif
                            const off_t beforeRead = tailOffset;
                            ReadRunnerOutputDelta(tailFD, &tailOffset, outputCarry, nullptr, outputHandler);
                            if (tailOffset > beforeRead) lastGrowth = [NSDate date];

                            NSDictionary* state = MOSAICReadControlPlist(responseDirectory, responseFileName, 1024 * 1024);
                            if (state != nil && ![state[@"state"] isEqualToString:@"progress"]) {
                                NSNumber* terminalSlot = state[@"runnerSlot"];
                                NSNumber* terminalGeneration = state[@"runnerGeneration"];
                                BOOL identityMatches = terminalSlot != nil && terminalGeneration != nil &&
                                    terminalSlot.unsignedIntegerValue == tailLease.slotIndex &&
                                    terminalGeneration.unsignedLongLongValue == tailLease.generation;

                                MOSAICGuestLaunchResult* terminal = [[MOSAICGuestLaunchResult alloc] init];
                                terminal.inputKey = requestID;
                                terminal.ran = identityMatches && [state[@"state"] isEqualToString:@"completed"];
                                terminal.title = identityMatches ? (state[@"title"] ?: MOSAICL(@"runtime.guest_terminated"))
                                    : @"Runner Response Discarded";
                                terminal.message = identityMatches ? (state[@"message"] ?: @"")
                                    : @"Slot/generation della risposta terminale non corrispondono alla lease.";
                                terminal.duration = [state[@"duration"] doubleValue];
                                terminal.exitCode = [state[@"exitCode"] integerValue];
                                if (outputHandler != nil) {
                                    outputHandler([NSString stringWithFormat:
                                        @"[MosaicRunner] stato finale Slot%lu/g%llu: %@%@",
                                        (unsigned long)tailLease.slotIndex,
                                        (unsigned long long)tailLease.generation,
                                        terminal.title,
                                        terminal.message.length > 0
                                            ? [NSString stringWithFormat:@" — %@", terminal.message] : @""]);
                                }
                                if (terminationHandler != nil) terminationHandler(terminal);
                                finalized = YES;
                                if (identityMatches) MOSAICRecycleRunnerLease(tailLease, outputHandler);
                                else MOSAICQuarantineRunnerLease(tailLease, outputHandler,
                                    @"risposta terminale con identità non valida");
                                break;
                            }

                            if (-[lastGrowth timeIntervalSinceNow] > 20.0) {
                                MOSAICGuestLaunchResult* terminal = [[MOSAICGuestLaunchResult alloc] init];
                                terminal.inputKey = requestID;
                                terminal.ran = NO;
                                terminal.remainsRunning = NO;
                                terminal.title = MOSAICL(@"runtime.runner.runner_supervision_lost");
                                terminal.message = @"Heartbeat missing: process termination cannot be proven, so the slot remains quarantined.";
                                terminal.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
                                if (outputHandler != nil)
                                    outputHandler(@"[MosaicRunner] heartbeat perso; nessun riuso della sandbox finché la terminazione non è autorevole.");
                                if (terminationHandler != nil) terminationHandler(terminal);
                                finalized = YES;
                                MOSAICQuarantineRunnerLease(tailLease, outputHandler,
                                                            @"heartbeat/supervisione persi");
                                break;
                            }
                            [NSThread sleepForTimeInterval:0.25];
                        }

                        if (tailFD >= 0) close(tailFD);
                        [fileManager removeItemAtURL:responseURL error:nil];
                        ClearSandboxSession(requestID);
                        [fileManager removeItemAtURL:requestDirectory error:nil];
                        if (!finalized) {
                            MOSAICGuestLaunchResult* terminal = [[MOSAICGuestLaunchResult alloc] init];
                            terminal.inputKey = requestID;
                            terminal.ran = NO;
                            terminal.title = MOSAICL(@"runtime.runner.runner_supervision_timed_out");
                            terminal.message = @"The guest did not produce an authoritative termination within the supervision window.";
                            terminal.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
                            if (terminationHandler != nil) terminationHandler(terminal);
                            MOSAICQuarantineRunnerLease(tailLease, outputHandler,
                                                        @"finestra di supervisione scaduta");
                        }
                    });
                    return result;
                }
            }
        }
        [NSThread sleepForTimeInterval:0.05];
    }

    if (response == nil) {
        result.title = MOSAICL(@"runtime.runner.aot_runner_waiting");
        result.message = @"The request started but did not produce an authoritative state within 180 seconds; slot quarantined.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICQuarantineRunnerLease(lease, outputHandler, @"timeout prima del primo stato runner");
        return result;
    }

    if ([response[@"state"] isEqualToString:@"progress"]) {
        result.title = MOSAICL(@"runtime.runner.aot_runner_blocked");
        NSString* phase = lastProgress[@"phase"] ?: @"unknown";
        NSString* detail = lastProgress[@"message"] ?: @"No details.";
        result.message = [NSString stringWithFormat:
            @"Timeout durante la fase '%@': %@. Slot in quarantena.", phase, detail];
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICQuarantineRunnerLease(lease, outputHandler, @"timeout con richiesta ancora progress");
        return result;
    }

    NSNumber* terminalSlot = response[@"runnerSlot"];
    NSNumber* terminalGeneration = response[@"runnerGeneration"];
    BOOL identityMatches = terminalSlot != nil && terminalGeneration != nil &&
        terminalSlot.unsignedIntegerValue == lease.slotIndex &&
        terminalGeneration.unsignedLongLongValue == lease.generation;
    result.ran = identityMatches && [response[@"state"] isEqualToString:@"completed"];
    result.title = identityMatches
        ? (response[@"title"] ?: (result.ran ? @"Guest terminato" : @"Avvio guest fallito"))
        : @"Risposta runner scartata";
    result.message = identityMatches
        ? (response[@"message"] ?: @"Risposta runner priva di dettagli.")
        : @"Slot/generation della risposta non corrispondono alla lease.";
    NSNumber* runnerDuration = response[@"duration"];
    result.duration = runnerDuration != nil ? runnerDuration.doubleValue
        : [[NSDate date] timeIntervalSinceDate:startedAt];
    result.exitCode = [response[@"exitCode"] integerValue];
    [fileManager removeItemAtURL:responseURL error:nil];
    ClearSandboxSession(requestID);
    [fileManager removeItemAtURL:requestDirectory error:nil];
    if (identityMatches) MOSAICRecycleRunnerLease(lease, outputHandler);
    else MOSAICQuarantineRunnerLease(lease, outputHandler,
                                     @"risposta sincrona con identità non valida");
    return result;
}

#endif  // TARGET_OS_IOS
