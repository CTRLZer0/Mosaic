/*
 * Mosaic — isolated runner execution.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Changelog:
 * - 2026-09-01 — retain the NSExtension request owner for the lifetime of a running guest.
 * - 2026-08-31 — do not treat Control Center / screenshot inactivity as a lost runner heartbeat.
 */
#import "MosaicLaunchInternal.h"

#import <TargetConditionals.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#include <stdatomic.h>
#endif

#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRunnerTransport.h"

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

void AppendOutputDelta(NSData* output,
                       NSUInteger* offset,
                       BOOL* sawFatalSignal,
                       void (^outputHandler)(NSString* line)) {
    if (offset == nullptr || output.length <= *offset) return;
    NSData* delta = [output subdataWithRange:NSMakeRange(*offset, output.length - *offset)];
    *offset = output.length;
    NSString* text = [[NSString alloc] initWithData:delta encoding:NSUTF8StringEncoding];
    if (text.length == 0) return;
    if (sawFatalSignal != nullptr &&
        [text rangeOfString:@"[MosaicRunner] guest fatal signal:"].location != NSNotFound) {
        *sawFatalSignal = YES;
    }
    if (outputHandler != nil)
        outputHandler([text stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet]);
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
        result.title = @"Runner AOT non disponibile";
        result.message = @"Il contenitore della runner slot non è accessibile.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSString* requestID = MOSAICRunnerTransportKey(lease.slotIndex, lease.generation);
    NSURL* requestDirectory = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/requests" isDirectory:YES]
        URLByAppendingPathComponent:requestID isDirectory:YES];
    NSURL* responseDirectory = [groupURL URLByAppendingPathComponent:@"MosaicRunner/responses" isDirectory:YES];
    NSURL* responseURL = [responseDirectory
        URLByAppendingPathComponent:[requestID stringByAppendingString:@".plist"]];
    NSURL* outputURL = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner/output" isDirectory:YES]
        URLByAppendingPathComponent:requestID] URLByAppendingPathExtension:@"log"];

    NSError* error = nil;
    if (![fileManager createDirectoryAtURL:requestDirectory withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![fileManager createDirectoryAtURL:responseDirectory withIntermediateDirectories:YES attributes:nil error:&error]) {
        result.title = @"Preparazione runner fallita";
        result.message = error.localizedDescription ?: @"Creazione del transport slot fallita.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSBundle* pluginBundle = EmbeddedRunnerBundle(lease.extensionIdentifier);
    if (pluginBundle == nil || ![pluginBundle.bundleIdentifier isEqualToString:lease.extensionIdentifier]) {
        result.title = @"Runner AOT non installato";
        result.message = [NSString stringWithFormat:@"Runner Slot%lu (%@) non presente nel bundle mobile.",
            (unsigned long)lease.slotIndex, lease.extensionIdentifier];
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSExtension* extension = [NSExtension extensionWithIdentifier:lease.extensionIdentifier error:&error];
    if (extension == nil) {
        result.title = @"Runner AOT non disponibile";
        result.message = error.localizedDescription ?: @"Impossibile aprire l'estensione della slot.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSExtensionItem* item = [[NSExtensionItem alloc] init];
    NSMutableDictionary* requestInfo = [@{
        @"requestID" : requestID,
        @"runnerSlot" : @(lease.slotIndex),
        @"runnerGeneration" : @(lease.generation),
        @"guestBundlePath" : preparedBundle.bundleURL.path,
        @"bundleCacheKey" : preparedBundle.cacheKey,
        @"executableRelativePath" : preparedBundle.executableRelativePath,
        @"guestArguments" : guestArguments ?: @[],
    } mutableCopy];

    NSMutableDictionary* guestEnvironment = [NSMutableDictionary dictionary];
    NSString* token = nil;
    if (SafeEnvironmentToken(getenv("MOSAIC_AUTOTEST_QT_PLATFORM"), &token))
        guestEnvironment[@"QT_QPA_PLATFORM"] = token;
    token = nil;
    if (SafeEnvironmentToken(getenv("MOSAIC_AUTOTEST_QT_STYLE"), &token))
        guestEnvironment[@"QT_STYLE_OVERRIDE"] = token;
    if (guestEnvironment.count > 0) requestInfo[@"guestEnvironment"] = guestEnvironment;

    item.userInfo = requestInfo;
    NSUUID* request = [extension beginExtensionRequestWithInputItems:@[item] error:&error];
    if (request == nil) {
        result.title = @"Avvio runner fallito";
        result.message = error.localizedDescription ?: @"La richiesta NSExtension è fallita.";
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
    NSUInteger outputOffset = 0;
    BOOL sawFatalSignal = NO;

    while ([deadline timeIntervalSinceNow] > 0.0) {
        NSData* output = [NSData dataWithContentsOfURL:outputURL];
        AppendOutputDelta(output, &outputOffset, &sawFatalSignal, outputHandler);
        response = [NSDictionary dictionaryWithContentsOfURL:responseURL];

        if (sawFatalSignal && (response == nil || [response[@"state"] isEqualToString:@"progress"])) {
            result.inputKey = requestID;
            result.ran = NO;
            result.title = @"Guest crash rilevato";
            result.message = @"Il runner ha registrato un segnale fatale; l'output è stato acquisito prima della sanitizzazione della slot.";
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            [fileManager removeItemAtURL:responseURL error:nil];
            [fileManager removeItemAtURL:requestDirectory error:nil];
            MOSAICRecycleRunnerLease(lease, outputHandler);
            return result;
        }

        if (response != nil) {
            NSString* state = response[@"state"];
            if (![state isEqualToString:@"progress"]) break;
            lastProgress = response;
            NSString* phase = response[@"phase"];
            if (![phase isEqualToString:lastPhase]) {
                lastPhase = phase;
                if (![phase isEqualToString:@"running"] && outputHandler != nil &&
                    [response[@"message"] length] > 0) outputHandler(response[@"message"]);
            }

            if ([phase isEqualToString:@"running"]) {
                if (runningSince == nil) runningSince = [NSDate date];
                if (-[runningSince timeIntervalSinceNow] >= preparedBundle.startupGracePeriod) {
                    result.ran = YES;
                    result.remainsRunning = YES;
                    result.title = @"Guest avviato";
                    result.message = [NSString stringWithFormat:
                        @"Entry point attivo in Runner Slot%lu generation %llu.",
                        (unsigned long)lease.slotIndex,
                        (unsigned long long)lease.generation];
                    NSNumber* runnerDuration = response[@"duration"];
                    result.duration = runnerDuration != nil ? runnerDuration.doubleValue
                        : [[NSDate date] timeIntervalSinceDate:startedAt];

                    MOSAICRunnerLease* tailLease = [lease copy];
                    // `beginExtensionRequestWithInputItems:` starts the PlugInKit request but
                    // does not make this local client object part of the tail supervisor's
                    // ownership graph.  Once this function returns, releasing it can tear down
                    // a still-running runner before its first heartbeat.  Capture it in the
                    // supervisor until an authoritative terminal response is observed.
                    NSExtension* activeExtension = extension;
                    const NSUInteger initialOutputOffset = outputOffset;
                    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                        (void)activeExtension;
                        NSFileHandle* tail = [NSFileHandle fileHandleForReadingFromURL:outputURL error:nil];
                        if (tail != nil && initialOutputOffset > 0) {
                            @try { [tail seekToFileOffset:initialOutputOffset]; }
                            @catch (__unused NSException* exception) { [tail closeFile]; tail = nil; }
                        }

                        NSDate* streamDeadline = [NSDate dateWithTimeIntervalSinceNow:6.0 * 3600.0];
                        NSDate* lastGrowth = [NSDate date];
                        BOOL finalized = NO;
                        while ([streamDeadline timeIntervalSinceNow] > 0.0) {
#if TARGET_OS_IOS
                            if (!MosaicHostForegroundActive()) {
                                lastGrowth = [NSDate date];
                                [NSThread sleepForTimeInterval:0.50];
                                continue;
                            }
#endif
                            NSData* delta = tail != nil ? [tail readDataToEndOfFile] : nil;
                            if (delta.length > 0) {
                                lastGrowth = [NSDate date];
                                NSString* text = [[NSString alloc] initWithData:delta encoding:NSUTF8StringEncoding];
                                if (outputHandler != nil && text.length > 0)
                                    outputHandler([text stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet]);
                            }

                            NSDictionary* state = [NSDictionary dictionaryWithContentsOfURL:responseURL];
                            if (state != nil && ![state[@"state"] isEqualToString:@"progress"]) {
                                NSNumber* terminalSlot = state[@"runnerSlot"];
                                NSNumber* terminalGeneration = state[@"runnerGeneration"];
                                BOOL identityMatches = terminalSlot != nil && terminalGeneration != nil &&
                                    terminalSlot.unsignedIntegerValue == tailLease.slotIndex &&
                                    terminalGeneration.unsignedLongLongValue == tailLease.generation;

                                MOSAICGuestLaunchResult* terminal = [[MOSAICGuestLaunchResult alloc] init];
                                terminal.inputKey = requestID;
                                terminal.ran = identityMatches && [state[@"state"] isEqualToString:@"completed"];
                                terminal.title = identityMatches ? (state[@"title"] ?: @"Guest terminato")
                                    : @"Risposta runner scartata";
                                terminal.message = identityMatches ? (state[@"message"] ?: @"")
                                    : @"Slot/generation della risposta terminale non corrispondono alla lease.";
                                terminal.duration = [state[@"duration"] doubleValue];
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
                                terminal.title = @"Supervisione runner persa";
                                terminal.message = @"Heartbeat assente: la terminazione del processo non è dimostrabile, quindi la slot resta in quarantena.";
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

                        [tail closeFile];
                        [fileManager removeItemAtURL:responseURL error:nil];
                        [fileManager removeItemAtURL:requestDirectory error:nil];
                        if (!finalized) {
                            MOSAICGuestLaunchResult* terminal = [[MOSAICGuestLaunchResult alloc] init];
                            terminal.inputKey = requestID;
                            terminal.ran = NO;
                            terminal.title = @"Supervisione runner scaduta";
                            terminal.message = @"Il guest non ha prodotto una terminazione autorevole entro la finestra di supervisione.";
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
        result.title = @"Runner AOT in attesa";
        result.message = @"La richiesta è partita ma non ha prodotto stato autorevole entro 180 secondi; slot in quarantena.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICQuarantineRunnerLease(lease, outputHandler, @"timeout prima del primo stato runner");
        return result;
    }

    if ([response[@"state"] isEqualToString:@"progress"]) {
        result.title = @"Runner AOT bloccato";
        NSString* phase = lastProgress[@"phase"] ?: @"sconosciuta";
        NSString* detail = lastProgress[@"message"] ?: @"Nessun dettaglio.";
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
    [fileManager removeItemAtURL:responseURL error:nil];
    [fileManager removeItemAtURL:requestDirectory error:nil];
    if (identityMatches) MOSAICRecycleRunnerLease(lease, outputHandler);
    else MOSAICQuarantineRunnerLease(lease, outputHandler,
                                     @"risposta sincrona con identità non valida");
    return result;
}

#endif  // TARGET_OS_IOS
