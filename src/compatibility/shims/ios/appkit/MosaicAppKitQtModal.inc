/*
 * Mosaic — Qt Cocoa modal-session compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: lightweight NSApplication modal sessions used by Qt's Cocoa dispatcher.
 * Changelog:
 * - 2026-08-29 — pump the runner input stream while Qt waits in modal loops.
 * - 2026-08-29 — implement application-modal QDialog/QMessageBox sessions.
 */

#include <stdlib.h>

typedef struct MosaicQtModalSessionState {
    __unsafe_unretained NSWindow* window;
    BOOL running;
    NSInteger response;
} MosaicQtModalSessionState;

enum {
    MosaicNSModalResponseStop = -1000,
    MosaicNSModalResponseAbort = -1001,
    MosaicNSModalResponseContinue = -1002,
};

static char MosaicQtModalSessionsKey;

static NSMutableArray<NSValue*>* MosaicQtModalSessions(NSApplication* application) {
    NSMutableArray<NSValue*>* sessions = objc_getAssociatedObject(application,
                                                                  &MosaicQtModalSessionsKey);
    if (sessions == nil) {
        sessions = [NSMutableArray array];
        objc_setAssociatedObject(application,
                                 &MosaicQtModalSessionsKey,
                                 sessions,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return sessions;
}

static MosaicQtModalSessionState* MosaicQtTopModalSession(NSApplication* application) {
    NSArray<NSValue*>* sessions = MosaicQtModalSessions(application);
    for (NSValue* value in sessions.reverseObjectEnumerator) {
        MosaicQtModalSessionState* session = value.pointerValue;
        if (session != NULL && session->running) return session;
    }
    return NULL;
}

static void MosaicQtStopTopModalSession(NSApplication* application, NSInteger response) {
    MosaicQtModalSessionState* session = MosaicQtTopModalSession(application);
    if (session == NULL) return;
    session->running = NO;
    session->response = response;
}

static id MosaicQtActiveModalWindow(id application, SEL selector) {
    (void)selector;
    MosaicQtModalSessionState* session = MosaicQtTopModalSession(application);
    return session != NULL ? session->window : nil;
}

@interface NSApplication (MosaicQtCocoaModalSessionContract)
- (void*)beginModalSessionForWindow:(NSWindow*)window;
- (NSInteger)runModalSession:(void*)session;
- (void)endModalSession:(void*)session;
- (void)stopModal;
- (void)stopModalWithCode:(NSInteger)returnCode;
- (void)abortModal;
- (NSEvent*)mosaicQt_nextEventMatchingMask:(NSUInteger)mask
                                  untilDate:(NSDate*)expiration
                                     inMode:(NSString*)mode
                                    dequeue:(BOOL)dequeue;
@end

@implementation NSApplication (MosaicQtCocoaModalSessionContract)
+ (void)load {
    // MosaicAppKitQtWindowExtras provides a bootstrap modalWindow selector so
    // Qt can link safely before any modal loop exists. Install the stateful IMP
    // here without declaring the same Objective-C method in two categories.
    class_replaceMethod(self,
                        NSSelectorFromString(@"modalWindow"),
                        (IMP)MosaicQtActiveModalWindow,
                        "@@:");

    // Qt's Cocoa dispatcher uses nextEventMatchingMask: as its blocking wait
    // inside modal sessions. The legacy Mosaic facade returned nil immediately,
    // which turns QDialog::exec() into a hot spin. Replace it with a bounded
    // run-loop/input pump; host input is already delivered directly by
    // MosaicPollInputEvents, so no synthetic NSEvent has to be returned here.
    Method original = class_getInstanceMethod(self,
        NSSelectorFromString(@"nextEventMatchingMask:untilDate:inMode:dequeue:"));
    Method shim = class_getInstanceMethod(self,
        @selector(mosaicQt_nextEventMatchingMask:untilDate:inMode:dequeue:));
    if (original != NULL && shim != NULL) method_exchangeImplementations(original, shim);
}

- (void*)beginModalSessionForWindow:(NSWindow*)window {
    if (window == nil) return NULL;

    MosaicQtModalSessionState* session = calloc(1, sizeof(*session));
    if (session == NULL) return NULL;

    session->window = window;
    session->running = YES;
    session->response = MosaicNSModalResponseContinue;
    [MosaicQtModalSessions(self) addObject:[NSValue valueWithPointer:session]];

    // Qt remains the event-loop owner. We only mirror the window activation
    // semantics that beginModalSessionForWindow: normally provides.
    [window makeKeyAndOrderFront:nil];
    return session;
}

- (NSInteger)runModalSession:(void*)opaqueSession {
    MosaicQtModalSessionState* session = opaqueSession;
    if (session == NULL) return MosaicNSModalResponseStop;
    return session->running ? MosaicNSModalResponseContinue : session->response;
}

- (void)endModalSession:(void*)opaqueSession {
    MosaicQtModalSessionState* session = opaqueSession;
    if (session == NULL) return;

    NSMutableArray<NSValue*>* sessions = MosaicQtModalSessions(self);
    NSUInteger index = [sessions indexOfObjectPassingTest:
        ^BOOL(NSValue* value, NSUInteger idx, BOOL* stop) {
            (void)idx;
            MosaicQtModalSessionState* candidate = value.pointerValue;
            if (candidate == session) {
                *stop = YES;
                return YES;
            }
            return NO;
        }];
    if (index != NSNotFound) [sessions removeObjectAtIndex:index];

    session->running = NO;
    session->window = nil;
    free(session);
}

- (void)stopModal {
    MosaicQtStopTopModalSession(self, MosaicNSModalResponseStop);
}

- (void)stopModalWithCode:(NSInteger)returnCode {
    MosaicQtStopTopModalSession(self, returnCode);
}

- (void)abortModal {
    MosaicQtStopTopModalSession(self, MosaicNSModalResponseAbort);
}

- (NSEvent*)mosaicQt_nextEventMatchingMask:(NSUInteger)mask
                                  untilDate:(NSDate*)expiration
                                     inMode:(NSString*)mode
                                    dequeue:(BOOL)dequeue {
    (void)mask;
    (void)dequeue;

    MosaicPollInputEvents();

    // Never inherit Cocoa's potentially unbounded distant-future sleep: the
    // Mosaic input transport is a file-backed stream and has no native event
    // source to wake AppKit. Poll at 60 Hz at most, while still allowing CF/
    // Foundation timers and dispatch-main work to advance.
    NSTimeInterval wait = 1.0 / 60.0;
    if (expiration != nil) {
        NSTimeInterval requested = [expiration timeIntervalSinceNow];
        if (requested <= 0) wait = 0;
        else if (requested < wait) wait = requested;
    }

    if (wait > 0) {
        NSString* runMode = mode.length > 0 ? mode : NSDefaultRunLoopMode;
        [[NSRunLoop currentRunLoop] runMode:runMode
                                 beforeDate:[NSDate dateWithTimeIntervalSinceNow:wait]];
    }

    MosaicPollInputEvents();
    return nil;
}
@end
