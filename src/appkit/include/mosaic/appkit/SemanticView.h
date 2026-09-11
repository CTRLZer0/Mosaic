// Mosaic ? backend-neutral AppKit view semantics.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdint.h>
#include <mosaic/appkit/SemanticWindow.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct MosaicAppKitViewSemanticState {
    MosaicAppKitSemanticRect frame;
    MosaicAppKitSemanticRect bounds;
    uintptr_t superview;
    uintptr_t window;
    uintptr_t layer;
    uint64_t autoresizingMask;
    uint64_t allowedTouchTypes;
    int64_t focusRingType;
    uint8_t hidden;
    uint8_t wantsLayer;
    uint8_t autoresizesSubviews;
    uint8_t postsFrameChangedNotifications;
    uint8_t postsBoundsChangedNotifications;
    uint8_t wantsBestResolutionOpenGLSurface;
} MosaicAppKitViewSemanticState;

void MosaicAppKitViewSemanticInit(MosaicAppKitViewSemanticState* state);
MosaicAppKitSemanticRect MosaicAppKitViewSemanticFrame(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetFrame(MosaicAppKitViewSemanticState* state, MosaicAppKitSemanticRect value);
MosaicAppKitSemanticRect MosaicAppKitViewSemanticBounds(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetBounds(MosaicAppKitViewSemanticState* state, MosaicAppKitSemanticRect value);
void MosaicAppKitViewSemanticSetFrameOrigin(MosaicAppKitViewSemanticState* state, double x, double y);
void MosaicAppKitViewSemanticSetFrameSize(MosaicAppKitViewSemanticState* state, double width, double height);
void MosaicAppKitViewSemanticSetSuperview(MosaicAppKitViewSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitViewSemanticSuperview(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetWindow(MosaicAppKitViewSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitViewSemanticWindow(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetHidden(MosaicAppKitViewSemanticState* state, int value);
int MosaicAppKitViewSemanticIsHidden(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetWantsLayer(MosaicAppKitViewSemanticState* state, int value);
int MosaicAppKitViewSemanticWantsLayer(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetLayer(MosaicAppKitViewSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitViewSemanticLayer(const MosaicAppKitViewSemanticState* state);
void MosaicAppKitViewSemanticSetBestResolutionOpenGL(MosaicAppKitViewSemanticState* state, int value);
int MosaicAppKitViewSemanticBestResolutionOpenGL(const MosaicAppKitViewSemanticState* state);
#ifdef __cplusplus
}
#endif
