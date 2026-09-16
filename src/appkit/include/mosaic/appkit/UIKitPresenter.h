// Mosaic — single backend-neutral UIKit presentation authority.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t MosaicUIKitHandle;

typedef struct MosaicUIKitRect {
    double x;
    double y;
    double width;
    double height;
} MosaicUIKitRect;

typedef enum MosaicUIKitObjectKind {
    MOSAIC_UIKIT_OBJECT_INVALID = 0,
    MOSAIC_UIKIT_OBJECT_WINDOW = 1,
    MOSAIC_UIKIT_OBJECT_VIEW = 2,
    MOSAIC_UIKIT_OBJECT_LABEL = 3,
    MOSAIC_UIKIT_OBJECT_BUTTON = 4,
} MosaicUIKitObjectKind;

typedef enum MosaicUIKitPixelFormat {
    MOSAIC_UIKIT_PIXEL_FORMAT_INVALID = 0,
    MOSAIC_UIKIT_PIXEL_FORMAT_XRGB1555_LE = 1,
    MOSAIC_UIKIT_PIXEL_FORMAT_RGBA8888 = 2,
} MosaicUIKitPixelFormat;

typedef enum MosaicUIKitSubviewPlacement {
    MOSAIC_UIKIT_SUBVIEW_FRONT = 0,
    MOSAIC_UIKIT_SUBVIEW_BACK = 1,
    MOSAIC_UIKIT_SUBVIEW_ABOVE = 2,
    MOSAIC_UIKIT_SUBVIEW_BELOW = 3,
    MOSAIC_UIKIT_SUBVIEW_AT_INDEX = 4,
} MosaicUIKitSubviewPlacement;

typedef enum MosaicUIKitPointerPhase {
    MOSAIC_UIKIT_POINTER_BEGAN = 0,
    MOSAIC_UIKIT_POINTER_MOVED = 1,
    MOSAIC_UIKIT_POINTER_ENDED = 2,
    MOSAIC_UIKIT_POINTER_CANCELLED = 3,
} MosaicUIKitPointerPhase;

typedef void (*MosaicUIKitPointerEventCallback)(MosaicUIKitHandle object,
                                                MosaicUIKitPointerPhase phase,
                                                double x, double y, double timestamp,
                                                void* context);

/// Resets all presenter-owned semantic state. Platform objects remain owned by
/// the platform presenter and are released according to that backend's policy.
void MosaicUIKitPresenterReset(void);

MosaicUIKitHandle MosaicUIKitPresenterCreateWindow(MosaicUIKitRect contentRect);
MosaicUIKitHandle MosaicUIKitPresenterCreateView(MosaicUIKitRect frame);
MosaicUIKitHandle MosaicUIKitPresenterCreateLabel(MosaicUIKitRect frame,
                                                  const char* utf8Text);

MosaicUIKitHandle MosaicUIKitPresenterWindowContentView(MosaicUIKitHandle window);
void MosaicUIKitPresenterSetFrame(MosaicUIKitHandle object, MosaicUIKitRect frame);
MosaicUIKitRect MosaicUIKitPresenterFrame(MosaicUIKitHandle object);
void MosaicUIKitPresenterAddSubview(MosaicUIKitHandle parent, MosaicUIKitHandle child);
void MosaicUIKitPresenterPlaceSubview(MosaicUIKitHandle parent, MosaicUIKitHandle child,
                                      MosaicUIKitHandle relativeTo, size_t index,
                                      MosaicUIKitSubviewPlacement placement);
void MosaicUIKitPresenterRemoveFromSuperview(MosaicUIKitHandle child);
size_t MosaicUIKitPresenterSubviewCount(MosaicUIKitHandle parent);
MosaicUIKitHandle MosaicUIKitPresenterSubviewAtIndex(MosaicUIKitHandle parent, size_t index);
void MosaicUIKitPresenterSetLabelText(MosaicUIKitHandle label, const char* utf8Text);
void MosaicUIKitPresenterSetLabelAlignment(MosaicUIKitHandle label, uint64_t alignment);
void MosaicUIKitPresenterSetLabelTextRGBA(MosaicUIKitHandle label, double red, double green,
                                           double blue, double alpha);
void MosaicUIKitPresenterSetViewImageData(MosaicUIKitHandle object, const void* bytes, size_t length);
void MosaicUIKitPresenterSetViewBitmap(MosaicUIKitHandle object, const void* bytes, size_t length,
                                       uint32_t width, uint32_t height, uint32_t bytesPerRow,
                                       MosaicUIKitPixelFormat format);
void MosaicUIKitPresenterSetViewAlpha(MosaicUIKitHandle object, double alpha);
void MosaicUIKitPresenterSetViewBackgroundRGBA(MosaicUIKitHandle object, double red, double green,
                                               double blue, double alpha);
void MosaicUIKitPresenterSetTitle(MosaicUIKitHandle window, const char* utf8Title);
void MosaicUIKitPresenterPresent(MosaicUIKitHandle window);
void MosaicUIKitPresenterHide(MosaicUIKitHandle window);
/// Processes currently pending host UI events without blocking. Guest runtimes
/// call this only at cooperative runtime boundaries so host UI stays responsive.
void MosaicUIKitPresenterPumpEvents(void);
void MosaicUIKitPresenterRunEventLoop(void);
void MosaicUIKitPresenterSetPointerEventCallback(MosaicUIKitPointerEventCallback callback,
                                                  void* context);
void MosaicUIKitPresenterDispatchPointerEvent(MosaicUIKitHandle object,
                                               MosaicUIKitPointerPhase phase,
                                               double x, double y, double timestamp);

MosaicUIKitObjectKind MosaicUIKitPresenterObjectKind(MosaicUIKitHandle object);
MosaicUIKitHandle MosaicUIKitPresenterSuperview(MosaicUIKitHandle object);
int MosaicUIKitPresenterIsVisible(MosaicUIKitHandle window);
size_t MosaicUIKitPresenterObjectCount(void);
size_t MosaicUIKitPresenterPresentedWindowCount(void);

/// Returns the host object behind a semantic UIKit handle. This is an adapter
/// escape hatch only; guest runtimes should keep using the semantic API above.
void* MosaicUIKitPresenterHostObject(MosaicUIKitHandle object);

#ifdef __cplusplus
}
#endif
