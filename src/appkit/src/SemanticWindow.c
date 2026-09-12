// Mosaic — backend-neutral AppKit window semantics.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/SemanticWindow.h>

#include <float.h>
#include <string.h>

static int semanticBool(int value) {
    return value != 0;
}

void MosaicAppKitWindowSemanticInit(MosaicAppKitWindowSemanticState* state) {
    if (state == NULL) return;
    memset(state, 0, sizeof(*state));
    state->contentMaxSize.width = DBL_MAX;
    state->contentMaxSize.height = DBL_MAX;
    state->resizeIncrements.width = 1.0;
    state->resizeIncrements.height = 1.0;
    state->alphaValue = 1.0;
    state->hasShadow = 1;
    for (size_t edge = 0; edge < 4; ++edge) {
        state->borderAutorecalculates[edge] = 1;
    }
}

MosaicAppKitSemanticRect MosaicAppKitWindowSemanticContentRect(
    const MosaicAppKitWindowSemanticState* state) {
    const MosaicAppKitSemanticRect zero = {0.0, 0.0, 0.0, 0.0};
    return state != NULL ? state->contentRect : zero;
}

void MosaicAppKitWindowSemanticSetContentRect(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticRect value) {
    if (state == NULL) return;
    state->contentRect = value;
    state->frame = value;
}

MosaicAppKitSemanticRect MosaicAppKitWindowSemanticFrame(
    const MosaicAppKitWindowSemanticState* state) {
    const MosaicAppKitSemanticRect zero = {0.0, 0.0, 0.0, 0.0};
    return state != NULL ? state->frame : zero;
}

void MosaicAppKitWindowSemanticSetFrame(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticRect value) {
    if (state == NULL) return;
    state->frame = value;
    state->contentRect = value;
}

void MosaicAppKitWindowSemanticOrderFront(MosaicAppKitWindowSemanticState* state) {
    if (state == NULL) return;
    state->visible = 1;
    state->keyWindow = 1;
    state->mainWindow = 1;
}

void MosaicAppKitWindowSemanticOrderOut(MosaicAppKitWindowSemanticState* state) {
    if (state == NULL) return;
    state->visible = 0;
    state->keyWindow = 0;
    state->mainWindow = 0;
}

int MosaicAppKitWindowSemanticIsKeyWindow(const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->keyWindow != 0;
}

int MosaicAppKitWindowSemanticIsMainWindow(const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->mainWindow != 0;
}

void MosaicAppKitWindowSemanticSetReleasedWhenClosed(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->releasedWhenClosed = (uint8_t)semanticBool(value);
}

int MosaicAppKitWindowSemanticReleasedWhenClosed(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->releasedWhenClosed != 0;
}

uint64_t MosaicAppKitWindowSemanticStyleMask(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->styleMask : 0;
}
void MosaicAppKitWindowSemanticSetStyleMask(
    MosaicAppKitWindowSemanticState* state, uint64_t value) {
    if (state != NULL) state->styleMask = value;
}

uint64_t MosaicAppKitWindowSemanticCollectionBehavior(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->collectionBehavior : 0;
}

void MosaicAppKitWindowSemanticSetCollectionBehavior(
    MosaicAppKitWindowSemanticState* state, uint64_t value) {
    if (state != NULL) state->collectionBehavior = value;
}

int64_t MosaicAppKitWindowSemanticLevel(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->level : 0;
}

void MosaicAppKitWindowSemanticSetLevel(
    MosaicAppKitWindowSemanticState* state, int64_t value) {
    if (state != NULL) state->level = value;
}

int MosaicAppKitWindowSemanticHasShadow(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->hasShadow != 0;
}
void MosaicAppKitWindowSemanticSetHasShadow(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->hasShadow = (uint8_t)semanticBool(value);
}

int MosaicAppKitWindowSemanticIgnoresMouseEvents(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->ignoresMouseEvents != 0;
}

void MosaicAppKitWindowSemanticSetIgnoresMouseEvents(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->ignoresMouseEvents = (uint8_t)semanticBool(value);
}

double MosaicAppKitWindowSemanticAlphaValue(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->alphaValue : 1.0;
}

void MosaicAppKitWindowSemanticSetAlphaValue(
    MosaicAppKitWindowSemanticState* state, double value) {
    if (state != NULL) state->alphaValue = value;
}

int MosaicAppKitWindowSemanticTitlebarAppearsTransparent(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->titlebarAppearsTransparent != 0;
}
void MosaicAppKitWindowSemanticSetTitlebarAppearsTransparent(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) {
        state->titlebarAppearsTransparent = (uint8_t)semanticBool(value);
    }
}

MosaicAppKitSemanticSize MosaicAppKitWindowSemanticContentMinSize(
    const MosaicAppKitWindowSemanticState* state) {
    const MosaicAppKitSemanticSize zero = {0.0, 0.0};
    return state != NULL ? state->contentMinSize : zero;
}

void MosaicAppKitWindowSemanticSetContentMinSize(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticSize value) {
    if (state != NULL) state->contentMinSize = value;
}

MosaicAppKitSemanticSize MosaicAppKitWindowSemanticContentMaxSize(
    const MosaicAppKitWindowSemanticState* state) {
    const MosaicAppKitSemanticSize maximum = {DBL_MAX, DBL_MAX};
    return state != NULL ? state->contentMaxSize : maximum;
}

void MosaicAppKitWindowSemanticSetContentMaxSize(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticSize value) {
    if (state != NULL) state->contentMaxSize = value;
}
MosaicAppKitSemanticSize MosaicAppKitWindowSemanticResizeIncrements(
    const MosaicAppKitWindowSemanticState* state) {
    const MosaicAppKitSemanticSize fallback = {1.0, 1.0};
    return state != NULL ? state->resizeIncrements : fallback;
}

void MosaicAppKitWindowSemanticSetResizeIncrements(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticSize value) {
    if (state != NULL) state->resizeIncrements = value;
}

double MosaicAppKitWindowSemanticBorderThickness(
    const MosaicAppKitWindowSemanticState* state, size_t edge) {
    return state != NULL && edge < 4 ? state->borderThickness[edge] : 0.0;
}

void MosaicAppKitWindowSemanticSetBorderThickness(
    MosaicAppKitWindowSemanticState* state, size_t edge, double value) {
    if (state != NULL && edge < 4) state->borderThickness[edge] = value;
}

int MosaicAppKitWindowSemanticBorderAutorecalculates(
    const MosaicAppKitWindowSemanticState* state, size_t edge) {
    return state == NULL || edge >= 4 || state->borderAutorecalculates[edge] != 0;
}

void MosaicAppKitWindowSemanticSetBorderAutorecalculates(
    MosaicAppKitWindowSemanticState* state, size_t edge, int value) {
    if (state != NULL && edge < 4) {
        state->borderAutorecalculates[edge] = (uint8_t)semanticBool(value);
    }
}

void MosaicAppKitWindowSemanticSetFirstResponder(
    MosaicAppKitWindowSemanticState* state, uintptr_t value) {
    if (state != NULL) state->firstResponder = value;
}

uintptr_t MosaicAppKitWindowSemanticFirstResponder(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->firstResponder : 0;
}

void MosaicAppKitWindowSemanticSetDelegate(
    MosaicAppKitWindowSemanticState* state, uintptr_t value) {
    if (state != NULL) state->delegate = value;
}

uintptr_t MosaicAppKitWindowSemanticDelegate(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->delegate : 0;
}

void MosaicAppKitWindowSemanticSetRepresentedFilename(
    MosaicAppKitWindowSemanticState* state, uintptr_t value) {
    if (state != NULL) state->representedFilename = value;
}

uintptr_t MosaicAppKitWindowSemanticRepresentedFilename(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->representedFilename : 0;
}

void MosaicAppKitWindowSemanticSetParentWindow(
    MosaicAppKitWindowSemanticState* state, uintptr_t value) {
    if (state != NULL) state->parentWindow = value;
}

uintptr_t MosaicAppKitWindowSemanticParentWindow(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->parentWindow : 0;
}

void MosaicAppKitWindowSemanticSetWindowNumber(
    MosaicAppKitWindowSemanticState* state, int64_t value) {
    if (state != NULL) state->windowNumber = value;
}
int64_t MosaicAppKitWindowSemanticWindowNumber(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->windowNumber : 0;
}

int MosaicAppKitWindowSemanticAcceptsMouseMovedEvents(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->acceptsMouseMovedEvents != 0;
}

void MosaicAppKitWindowSemanticSetAcceptsMouseMovedEvents(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->acceptsMouseMovedEvents = (uint8_t)semanticBool(value);
}

int MosaicAppKitWindowSemanticHidesOnDeactivate(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->hidesOnDeactivate != 0;
}

void MosaicAppKitWindowSemanticSetHidesOnDeactivate(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->hidesOnDeactivate = (uint8_t)semanticBool(value);
}

int MosaicAppKitWindowSemanticIsMiniaturized(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->miniaturized != 0;
}
void MosaicAppKitWindowSemanticSetMiniaturized(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->miniaturized = (uint8_t)semanticBool(value);
}

int MosaicAppKitWindowSemanticIsZoomed(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->zoomed != 0;
}

void MosaicAppKitWindowSemanticToggleZoom(
    MosaicAppKitWindowSemanticState* state) {
    if (state != NULL) state->zoomed = (uint8_t)!state->zoomed;
}

int MosaicAppKitWindowSemanticToggleFullScreen(
    MosaicAppKitWindowSemanticState* state) {
    const uint64_t fullScreenMask = UINT64_C(1) << 14;
    if (state == NULL) return 0;
    const int entering = (state->styleMask & fullScreenMask) == 0;
    if (entering) state->styleMask |= fullScreenMask;
    else state->styleMask &= ~fullScreenMask;
    return entering;
}

int MosaicAppKitWindowSemanticIsVisible(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL && state->visible != 0;
}
void MosaicAppKitWindowSemanticSetVisible(
    MosaicAppKitWindowSemanticState* state, int value) {
    if (state != NULL) state->visible = (uint8_t)semanticBool(value);
}

void MosaicAppKitWindowSemanticAttachSheet(
    MosaicAppKitWindowSemanticState* parent, uintptr_t sheet) {
    if (parent != NULL) parent->attachedSheet = sheet;
}

void MosaicAppKitWindowSemanticSetSheetParent(
    MosaicAppKitWindowSemanticState* sheet, uintptr_t parent) {
    if (sheet != NULL) sheet->sheetParent = parent;
}

uintptr_t MosaicAppKitWindowSemanticAttachedSheet(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->attachedSheet : 0;
}

uintptr_t MosaicAppKitWindowSemanticSheetParent(
    const MosaicAppKitWindowSemanticState* state) {
    return state != NULL ? state->sheetParent : 0;
}

void MosaicAppKitWindowSemanticDetachSheet(
    MosaicAppKitWindowSemanticState* parent,
    MosaicAppKitWindowSemanticState* sheet) {
    if (parent != NULL) parent->attachedSheet = 0;
    if (sheet != NULL) sheet->sheetParent = 0;
}
