// Mosaic — backend-neutral AppKit window semantics.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MosaicAppKitSemanticSize {
    double width;
    double height;
} MosaicAppKitSemanticSize;

typedef struct MosaicAppKitSemanticRect {
    double x;
    double y;
    double width;
    double height;
} MosaicAppKitSemanticRect;

typedef struct MosaicAppKitWindowSemanticState {
    uint64_t styleMask;
    uint64_t collectionBehavior;
    int64_t level;
    MosaicAppKitSemanticRect contentRect;
    MosaicAppKitSemanticRect frame;
    MosaicAppKitSemanticSize contentMinSize;
    MosaicAppKitSemanticSize contentMaxSize;
    MosaicAppKitSemanticSize resizeIncrements;
    double alphaValue;
    double borderThickness[4];
    uintptr_t firstResponder;
    uintptr_t delegate;
    uintptr_t representedFilename;
    uintptr_t parentWindow;
    uintptr_t sheetParent;
    uintptr_t attachedSheet;
    int64_t windowNumber;
    uint8_t hasShadow;
    uint8_t ignoresMouseEvents;
    uint8_t titlebarAppearsTransparent;
    uint8_t acceptsMouseMovedEvents;
    uint8_t hidesOnDeactivate;
    uint8_t miniaturized;
    uint8_t zoomed;
    uint8_t visible;
    uint8_t keyWindow;
    uint8_t mainWindow;
    uint8_t releasedWhenClosed;
    uint8_t borderAutorecalculates[4];
} MosaicAppKitWindowSemanticState;

void MosaicAppKitWindowSemanticInit(MosaicAppKitWindowSemanticState* state);

MosaicAppKitSemanticRect MosaicAppKitWindowSemanticContentRect(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetContentRect(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticRect value);
MosaicAppKitSemanticRect MosaicAppKitWindowSemanticFrame(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetFrame(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticRect value);
void MosaicAppKitWindowSemanticOrderFront(MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticOrderOut(MosaicAppKitWindowSemanticState* state);
int MosaicAppKitWindowSemanticIsKeyWindow(const MosaicAppKitWindowSemanticState* state);
int MosaicAppKitWindowSemanticIsMainWindow(const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetReleasedWhenClosed(
    MosaicAppKitWindowSemanticState* state, int value);
int MosaicAppKitWindowSemanticReleasedWhenClosed(
    const MosaicAppKitWindowSemanticState* state);

uint64_t MosaicAppKitWindowSemanticStyleMask(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetStyleMask(
    MosaicAppKitWindowSemanticState* state, uint64_t value);
uint64_t MosaicAppKitWindowSemanticCollectionBehavior(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetCollectionBehavior(
    MosaicAppKitWindowSemanticState* state, uint64_t value);
int64_t MosaicAppKitWindowSemanticLevel(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetLevel(
    MosaicAppKitWindowSemanticState* state, int64_t value);
int MosaicAppKitWindowSemanticHasShadow(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetHasShadow(
    MosaicAppKitWindowSemanticState* state, int value);
int MosaicAppKitWindowSemanticIgnoresMouseEvents(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetIgnoresMouseEvents(
    MosaicAppKitWindowSemanticState* state, int value);

double MosaicAppKitWindowSemanticAlphaValue(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetAlphaValue(
    MosaicAppKitWindowSemanticState* state, double value);
int MosaicAppKitWindowSemanticTitlebarAppearsTransparent(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetTitlebarAppearsTransparent(
    MosaicAppKitWindowSemanticState* state, int value);

MosaicAppKitSemanticSize MosaicAppKitWindowSemanticContentMinSize(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetContentMinSize(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticSize value);
MosaicAppKitSemanticSize MosaicAppKitWindowSemanticContentMaxSize(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetContentMaxSize(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticSize value);
MosaicAppKitSemanticSize MosaicAppKitWindowSemanticResizeIncrements(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetResizeIncrements(
    MosaicAppKitWindowSemanticState* state, MosaicAppKitSemanticSize value);

double MosaicAppKitWindowSemanticBorderThickness(
    const MosaicAppKitWindowSemanticState* state, size_t edge);
void MosaicAppKitWindowSemanticSetBorderThickness(
    MosaicAppKitWindowSemanticState* state, size_t edge, double value);
int MosaicAppKitWindowSemanticBorderAutorecalculates(
    const MosaicAppKitWindowSemanticState* state, size_t edge);
void MosaicAppKitWindowSemanticSetBorderAutorecalculates(
    MosaicAppKitWindowSemanticState* state, size_t edge, int value);

void MosaicAppKitWindowSemanticSetFirstResponder(
    MosaicAppKitWindowSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitWindowSemanticFirstResponder(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetDelegate(
    MosaicAppKitWindowSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitWindowSemanticDelegate(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetRepresentedFilename(
    MosaicAppKitWindowSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitWindowSemanticRepresentedFilename(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetParentWindow(
    MosaicAppKitWindowSemanticState* state, uintptr_t value);
uintptr_t MosaicAppKitWindowSemanticParentWindow(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetWindowNumber(
    MosaicAppKitWindowSemanticState* state, int64_t value);
int64_t MosaicAppKitWindowSemanticWindowNumber(
    const MosaicAppKitWindowSemanticState* state);
int MosaicAppKitWindowSemanticAcceptsMouseMovedEvents(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetAcceptsMouseMovedEvents(
    MosaicAppKitWindowSemanticState* state, int value);
int MosaicAppKitWindowSemanticHidesOnDeactivate(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetHidesOnDeactivate(
    MosaicAppKitWindowSemanticState* state, int value);

int MosaicAppKitWindowSemanticIsMiniaturized(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetMiniaturized(
    MosaicAppKitWindowSemanticState* state, int value);
int MosaicAppKitWindowSemanticIsZoomed(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticToggleZoom(
    MosaicAppKitWindowSemanticState* state);
int MosaicAppKitWindowSemanticToggleFullScreen(
    MosaicAppKitWindowSemanticState* state);
int MosaicAppKitWindowSemanticIsVisible(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticSetVisible(
    MosaicAppKitWindowSemanticState* state, int value);

void MosaicAppKitWindowSemanticAttachSheet(
    MosaicAppKitWindowSemanticState* parent, uintptr_t sheet);
void MosaicAppKitWindowSemanticSetSheetParent(
    MosaicAppKitWindowSemanticState* sheet, uintptr_t parent);
uintptr_t MosaicAppKitWindowSemanticAttachedSheet(
    const MosaicAppKitWindowSemanticState* state);
uintptr_t MosaicAppKitWindowSemanticSheetParent(
    const MosaicAppKitWindowSemanticState* state);
void MosaicAppKitWindowSemanticDetachSheet(
    MosaicAppKitWindowSemanticState* parent,
    MosaicAppKitWindowSemanticState* sheet);

#ifdef __cplusplus
}
#endif
