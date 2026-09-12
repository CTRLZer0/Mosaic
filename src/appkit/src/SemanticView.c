// Mosaic ? backend-neutral AppKit view semantics.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/SemanticView.h>
#include <string.h>

static uint8_t b(int value) { return value != 0; }
void MosaicAppKitViewSemanticInit(MosaicAppKitViewSemanticState* state) {
    if (state == 0) return;
    memset(state, 0, sizeof(*state));
    state->autoresizesSubviews = 1;
    state->wantsBestResolutionOpenGLSurface = 1;
}
MosaicAppKitSemanticRect MosaicAppKitViewSemanticFrame(const MosaicAppKitViewSemanticState* state) {
    const MosaicAppKitSemanticRect zero = {0,0,0,0}; return state ? state->frame : zero;
}
void MosaicAppKitViewSemanticSetFrame(MosaicAppKitViewSemanticState* state, MosaicAppKitSemanticRect value) {
    if (!state) return; state->frame = value; state->bounds = (MosaicAppKitSemanticRect){0,0,value.width,value.height};
}
MosaicAppKitSemanticRect MosaicAppKitViewSemanticBounds(const MosaicAppKitViewSemanticState* state) {
    const MosaicAppKitSemanticRect zero = {0,0,0,0}; return state ? state->bounds : zero;
}
void MosaicAppKitViewSemanticSetBounds(MosaicAppKitViewSemanticState* state, MosaicAppKitSemanticRect value) {
    if (!state) return; state->bounds = value; state->frame.width = value.width; state->frame.height = value.height;
}
void MosaicAppKitViewSemanticSetFrameOrigin(MosaicAppKitViewSemanticState* state, double x, double y) {
    if (state) { state->frame.x=x; state->frame.y=y; }
}
void MosaicAppKitViewSemanticSetFrameSize(MosaicAppKitViewSemanticState* state, double width, double height) {
    if (!state) return; state->frame.width=width; state->frame.height=height; state->bounds.width=width; state->bounds.height=height;
}
void MosaicAppKitViewSemanticSetSuperview(MosaicAppKitViewSemanticState* state, uintptr_t value) { if (state) state->superview=value; }
uintptr_t MosaicAppKitViewSemanticSuperview(const MosaicAppKitViewSemanticState* state) { return state ? state->superview : 0; }
void MosaicAppKitViewSemanticSetWindow(MosaicAppKitViewSemanticState* state, uintptr_t value) { if (state) state->window=value; }
uintptr_t MosaicAppKitViewSemanticWindow(const MosaicAppKitViewSemanticState* state) { return state ? state->window : 0; }
void MosaicAppKitViewSemanticSetHidden(MosaicAppKitViewSemanticState* state, int value) { if (state) state->hidden=b(value); }
int MosaicAppKitViewSemanticIsHidden(const MosaicAppKitViewSemanticState* state) { return state && state->hidden; }
void MosaicAppKitViewSemanticSetWantsLayer(MosaicAppKitViewSemanticState* state, int value) { if (state) state->wantsLayer=b(value); }
int MosaicAppKitViewSemanticWantsLayer(const MosaicAppKitViewSemanticState* state) { return state && state->wantsLayer; }
void MosaicAppKitViewSemanticSetLayer(MosaicAppKitViewSemanticState* state, uintptr_t value) { if (state) state->layer=value; }
uintptr_t MosaicAppKitViewSemanticLayer(const MosaicAppKitViewSemanticState* state) { return state ? state->layer : 0; }
void MosaicAppKitViewSemanticSetBestResolutionOpenGL(MosaicAppKitViewSemanticState* state, int value) { if (state) state->wantsBestResolutionOpenGLSurface=b(value); }
int MosaicAppKitViewSemanticBestResolutionOpenGL(const MosaicAppKitViewSemanticState* state) { return !state || state->wantsBestResolutionOpenGLSurface; }
