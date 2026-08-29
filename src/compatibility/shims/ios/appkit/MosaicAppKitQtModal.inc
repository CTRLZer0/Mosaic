/*
 * Mosaic — Qt Cocoa modal-session compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: lightweight NSApplication modal sessions used by Qt's Cocoa dispatcher.
 * Changelog:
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
@end
