#if defined(__APPLE__)

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <TargetConditionals.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#endif
#import <objc/message.h>
#import <objc/runtime.h>

#include "AppleUIKit32Compat.h"
#include "AppleUIKit32StructuralCompat.h"
#include <ObjC32HostRuntime.h>
#include <mosaic/appkit/UIKitPresenter.h>

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mosaic::legacy32::detail {
namespace {

#if TARGET_OS_OSX

std::once_flag gUIKitCompatOnce;
id gCurrentDevice = nil;
id gMainScreen = nil;
id gSharedApplication = nil;
id gKeyWindow = nil;

char gPresenterHandleKey;
char gGuestObjectKey;
char gSuperviewKey;
char gSubviewsKey;
char gHiddenKey;
char gOpaqueKey;
char gClearsContextBeforeDrawingKey;
char gAlphaKey;
char gBackgroundColorKey;
char gTextKey;
char gViewControllerViewKey;
char gRootViewControllerKey;
char gTitleKey;
char gBadgeValueKey;
char gApplicationDelegateKey;
char gStatusBarHiddenKey;
char gStatusBarAnimationKey;
char gStatusBarOrientationKey;
char gIdleTimerDisabledKey;
char gNavigationControllersKey;
char gTabBarItemKey;
char gImageKey;
char gTagKey;
char gViewControllersKey;
char gSelectedIndexKey;
char gTabBarKey;
char gNavigationBarKey;
char gTintColorKey;
char gBarStyleKey;
char gTitleTextAttributesKey;
char gBackgroundImageKey;
char gNavigationItemKey;
char gNavigationControllerKey;
char gLeftBarButtonItemKey;
char gRightBarButtonItemKey;
char gLeftBarButtonItemsKey;
char gRightBarButtonItemsKey;
char gEnabledKey;
char gTargetKey;
char gActionKey;
char gControlActionsKey;
char gStyleKey;
char gAutoresizingMaskKey;
char gAlwaysBounceVerticalKey;
char gAlwaysBounceHorizontalKey;
char gContentInsetKey;
char gScrollIndicatorInsetsKey;
char gContentOffsetKey;
char gContentSizeKey;
char gScrollEnabledKey;
char gShowsHorizontalScrollIndicatorKey;
char gShowsVerticalScrollIndicatorKey;
char gUserInteractionEnabledKey;
char gMultipleTouchEnabledKey;
char gExclusiveTouchKey;
char gClipsToBoundsKey;
char gContentModeKey;
char gAutoresizesSubviewsKey;
char gTextAlignmentKey;
char gTextColorKey;
char gFontKey;
char gNumberOfLinesKey;
char gShadowColorKey;
char gShadowOffsetKey;
char gLineBreakModeKey;
char gAdjustsFontSizeKey;
char gAnimatingKey;
char gHidesWhenStoppedKey;
char gDelegateKey;
char gMinimumPressDurationKey;
char gGestureRecognizersKey;
char gGestureViewKey;
char gGestureStateKey;
char gGestureDirectionKey;
char gGestureTouchesRequiredKey;
char gGestureTapsRequiredKey;
char gGestureEnabledKey;
char gColorRedKey;
char gColorGreenKey;
char gColorBlueKey;
char gColorAlphaKey;
char gHostImageKey;
char gPresentedViewControllerKey;
char gPresentingViewControllerKey;
char gAlertMessageKey;
char gAlertActionsKey;
char gAlertHandlerKey;
char gAlertActionKey;
char gAlertControllerKey;
char gTouchLocationKey;
char gEventTouchesKey;
char gEventTimestampKey;

std::mutex gPresenterObjectMutex;
std::unordered_map<MosaicUIKitHandle, uintptr_t> gPresenterObjects;
std::mutex gLifecycleRequestMutex;
std::deque<AppleUIKit32LifecycleRequest> gLifecycleRequests;
std::mutex gBlockRequestMutex;
std::deque<AppleUIKit32BlockRequest> gBlockRequests;
std::mutex gTableReloadRequestMutex;
std::deque<AppleUIKit32TableReloadRequest> gTableReloadRequests;

uint32_t guestObjectForHost(id object) {
    NSNumber* value = objc_getAssociatedObject(object, &gGuestObjectKey);
    return value != nil ? value.unsignedIntValue : 0;
}

void enqueueGuestLifecycle(id object, std::string_view selector, id argument = nil,
                           id argument2 = nil) {
    const uint32_t guestObject = guestObjectForHost(object);
    if (guestObject == 0 || selector.empty())
        return;
    auto retainArgument = [](id value) -> uintptr_t {
        if (value == nil) return 0U;
        CFTypeRef retained = CFRetain((__bridge CFTypeRef)value);
        return reinterpret_cast<uintptr_t>(retained);
    };
    const uintptr_t hostArgument = retainArgument(argument);
    const uintptr_t hostArgument2 = retainArgument(argument2);
    std::scoped_lock lock(gLifecycleRequestMutex);
    gLifecycleRequests.push_back(
        {guestObject, std::string(selector), hostArgument, hostArgument2});
}

void guestCallbackNoArguments(id self, SEL command) {
    enqueueGuestLifecycle(self, sel_getName(command));
}

void guestCallbackObjectArgument(id self, SEL command, id argument) {
    enqueueGuestLifecycle(self, sel_getName(command), argument);
}

void guestCallbackTwoObjectArguments(id self, SEL command, id argument, id argument2) {
    enqueueGuestLifecycle(self, sel_getName(command), argument, argument2);
}

NSMutableArray* controlActions(id control, bool create) {
    NSMutableArray* actions = objc_getAssociatedObject(control, &gControlActionsKey);
    if (actions == nil && create) {
        actions = [NSMutableArray array];
        objc_setAssociatedObject(control, &gControlActionsKey, actions,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return actions;
}

void controlAddTarget(id self, SEL, id target, SEL action, uint64_t events) {
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-uikit-input] add-target sender=%08x target=%08x action=%s events=%llx\n",
                     guestObjectForHost(self), guestObjectForHost(target),
                     action != nullptr ? sel_getName(action) : "<null>",
                     static_cast<unsigned long long>(events));
    }
    if (target == nil || action == nullptr || events == 0U) return;
    NSMutableArray* actions = controlActions(self, true);
    [actions addObject:@{
        @"target": [NSValue valueWithNonretainedObject:target],
        @"action": NSStringFromSelector(action),
        @"events": @(events),
    }];
}

void controlRemoveTarget(id self, SEL, id target, SEL action, uint64_t events) {
    NSMutableArray* actions = controlActions(self, false);
    if (actions == nil || actions.count == 0U) return;
    NSString* actionName = action != nullptr ? NSStringFromSelector(action) : nil;
    NSIndexSet* matches = [actions indexesOfObjectsPassingTest:
        ^BOOL(NSDictionary* entry, NSUInteger, BOOL*) {
            id entryTarget = [entry[@"target"] nonretainedObjectValue];
            NSString* entryAction = entry[@"action"];
            const uint64_t entryEvents = [entry[@"events"] unsignedLongLongValue];
            const bool targetMatches = target == nil || entryTarget == target;
            const bool actionMatches = actionName == nil || [entryAction isEqualToString:actionName];
            const bool eventMatches = events == 0U || (entryEvents & events) != 0U;
            return targetMatches && actionMatches && eventMatches;
        }];
    if (matches.count != 0U) [actions removeObjectsAtIndexes:matches];
}

void enqueueControlActions(id control, MosaicUIKitPointerPhase phase) {
    uint64_t event = 0U;
    switch (phase) {
        case MOSAIC_UIKIT_POINTER_BEGAN: event = 1ULL << 0U; break;       // TouchDown
        case MOSAIC_UIKIT_POINTER_MOVED: event = 1ULL << 2U; break;       // TouchDragInside
        case MOSAIC_UIKIT_POINTER_ENDED: event = 1ULL << 6U; break;       // TouchUpInside
        case MOSAIC_UIKIT_POINTER_CANCELLED: event = 1ULL << 8U; break;   // TouchCancel
    }
    if (event == 0U) return;
    NSArray* actions = [controlActions(control, false) copy];
    for (NSDictionary* entry in actions) {
        const uint64_t mask = [entry[@"events"] unsignedLongLongValue];
        if ((mask & event) == 0U) continue;
        id actionTarget = [entry[@"target"] nonretainedObjectValue];
        NSString* actionName = entry[@"action"];
        if (actionTarget == nil || actionName.length == 0U) continue;
        enqueueGuestLifecycle(actionTarget, actionName.UTF8String, control);
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr,
                         "[legacy32-uikit-input] control-action sender=%08x target=%08x selector=%s events=%llx\n",
                         guestObjectForHost(control), guestObjectForHost(actionTarget),
                         actionName.UTF8String,
                         static_cast<unsigned long long>(mask));
        }
    }
    [actions release];
}

id constantString(NSString* value) {
    return value;
}

MosaicUIKitRect presenterRect(CGRect frame) {
    return {frame.origin.x, frame.origin.y, frame.size.width, frame.size.height};
}

CGRect cocoaRect(MosaicUIKitRect frame) {
    return CGRectMake(frame.x, frame.y, frame.width, frame.height);
}

MosaicUIKitHandle presenterHandle(id object) {
    NSNumber* value = objc_getAssociatedObject(object, &gPresenterHandleKey);
    return value != nil ? value.unsignedLongLongValue : 0;
}

void controllerDismiss(id self, SEL, BOOL animated, void* completion);

void setPresenterHandle(id object, MosaicUIKitHandle handle) {
    objc_setAssociatedObject(object, &gPresenterHandleKey, @(handle),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (object != nil && handle != 0) {
        std::scoped_lock lock(gPresenterObjectMutex);
        gPresenterObjects[handle] = reinterpret_cast<uintptr_t>((__bridge void*)object);
    }
}


CGPoint touchLocationInView(id self, SEL, id) {
    NSValue* value = objc_getAssociatedObject(self, &gTouchLocationKey);
    return value != nil ? NSPointToCGPoint(value.pointValue) : CGPointZero;
}

double eventTimestamp(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gEventTimestampKey);
    return value != nil ? value.doubleValue : 0.0;
}

id eventTouchesForView(id self, SEL, id) {
    id touches = objc_getAssociatedObject(self, &gEventTouchesKey);
    return touches != nil ? touches : [NSSet set];
}

id eventAllTouches(id self, SEL) {
    id touches = objc_getAssociatedObject(self, &gEventTouchesKey);
    return touches != nil ? touches : [NSSet set];
}

void enqueuePresenterPointerEvent(MosaicUIKitHandle handle, MosaicUIKitPointerPhase phase,
                                  double x, double y, double timestamp, void*) {
    uintptr_t rawObject = 0U;
    {
        std::scoped_lock lock(gPresenterObjectMutex);
        const auto found = gPresenterObjects.find(handle);
        if (found == gPresenterObjects.end()) return;
        rawObject = found->second;
    }
    id target = (__bridge id)reinterpret_cast<void*>(rawObject);
    if (target == nil) return;

    // Alert actions are host-side semantic hit targets. UIKit dismisses the
    // presenting alert automatically when an action is activated, then executes
    // the action's block. Never execute ARM32 from the AppKit event stack: queue
    // the block request and let Legacy32 re-enter the guest at a safe boundary.
    id alertAction = objc_getAssociatedObject(target, &gAlertActionKey);
    if (alertAction != nil) {
        if (phase == MOSAIC_UIKIT_POINTER_ENDED) {
            NSNumber* handler = objc_getAssociatedObject(alertAction, &gAlertHandlerKey);
            const uint32_t guestBlock = handler != nil ? handler.unsignedIntValue : 0U;
            const uint32_t guestAction = guestObjectForHost(alertAction);
            if (guestBlock != 0U) {
                std::scoped_lock lock(gBlockRequestMutex);
                gBlockRequests.push_back({guestBlock, guestAction});
            }
            id alertController = objc_getAssociatedObject(target, &gAlertControllerKey);
            if (alertController != nil)
                controllerDismiss(alertController, nullptr, YES, nullptr);
            if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
                trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
                std::fprintf(stderr,
                             "[legacy32-uikit-input] alert-action handle=%llu action=%08x block=%08x\n",
                             static_cast<unsigned long long>(handle), guestAction, guestBlock);
            }
        }
        return;
    }

    if (guestObjectForHost(target) == 0) return;

    enqueueControlActions(target, phase);

    Class touchClass = objc_getClass("UITouch");
    Class eventClass = objc_getClass("UIEvent");
    if (touchClass == Nil || eventClass == Nil) return;
    id touch = [[[touchClass alloc] init] autorelease];
    objc_setAssociatedObject(touch, &gTouchLocationKey,
                             [NSValue valueWithPoint:NSMakePoint(x, y)],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    NSSet* touches = [NSSet setWithObject:touch];
    id event = [[[eventClass alloc] init] autorelease];
    objc_setAssociatedObject(event, &gEventTouchesKey, touches,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(event, &gEventTimestampKey, @(timestamp),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    const char* selector = nullptr;
    switch (phase) {
        case MOSAIC_UIKIT_POINTER_BEGAN: selector = "touchesBegan:withEvent:"; break;
        case MOSAIC_UIKIT_POINTER_MOVED: selector = "touchesMoved:withEvent:"; break;
        case MOSAIC_UIKIT_POINTER_ENDED: selector = "touchesEnded:withEvent:"; break;
        case MOSAIC_UIKIT_POINTER_CANCELLED: selector = "touchesCancelled:withEvent:"; break;
    }
    if (selector == nullptr) return;
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-uikit-input] handle=%llu guest=%08x phase=%u x=%.1f y=%.1f\n",
                     static_cast<unsigned long long>(handle), guestObjectForHost(target),
                     static_cast<unsigned>(phase), x, y);
    }
    enqueueGuestLifecycle(target, selector, touches, event);
}

MosaicUIKitHandle ensureViewHandle(id object, CGRect frame) {
    MosaicUIKitHandle handle = presenterHandle(object);
    if (handle == 0) {
        handle = MosaicUIKitPresenterCreateView(presenterRect(frame));
        setPresenterHandle(object, handle);
    }
    return handle;
}

id viewInit(id self, SEL) {
    ensureViewHandle(self, CGRectMake(0.0, 0.0, 0.0, 0.0));
    return self;
}

id viewInitWithFrame(id self, SEL, CGRect frame) {
    ensureViewHandle(self, frame);
    return self;
}

CGRect viewFrame(id self, SEL) {
    return cocoaRect(MosaicUIKitPresenterFrame(presenterHandle(self)));
}

void viewSetFrame(id self, SEL, CGRect frame) {
    MosaicUIKitPresenterSetFrame(ensureViewHandle(self, frame), presenterRect(frame));
}

CGRect viewBounds(id self, SEL) {
    CGRect frame = viewFrame(self, nullptr);
    return CGRectMake(0.0, 0.0, frame.size.width, frame.size.height);
}

CGPoint viewCenter(id self, SEL) {
    const CGRect frame = viewFrame(self, nullptr);
    return CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame));
}

void viewSetCenter(id self, SEL, CGPoint center) {
    CGRect frame = viewFrame(self, nullptr);
    frame.origin.x = center.x - frame.size.width * 0.5;
    frame.origin.y = center.y - frame.size.height * 0.5;
    viewSetFrame(self, nullptr, frame);
}

NSMutableArray* mutableSubviews(id self, bool create) {
    auto* children = (NSMutableArray*)objc_getAssociatedObject(self, &gSubviewsKey);
    if (children == nil && create) {
        children = [NSMutableArray array];
        objc_setAssociatedObject(self, &gSubviewsKey, children, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return children;
}

bool wouldCreateSubviewCycle(id parent, id child) {
    for (id ancestor = parent; ancestor != nil;
         ancestor = objc_getAssociatedObject(ancestor, &gSuperviewKey)) {
        if (ancestor == child) return true;
    }
    return false;
}

void detachSubviewState(id child, bool detachPresenter) {
    id parent = objc_getAssociatedObject(child, &gSuperviewKey);
    if (parent != nil) {
        [mutableSubviews(parent, false) removeObjectIdenticalTo:child];
        objc_setAssociatedObject(child, &gSuperviewKey, nil, OBJC_ASSOCIATION_ASSIGN);
    }
    if (detachPresenter) {
        const MosaicUIKitHandle handle = presenterHandle(child);
        if (handle != 0) MosaicUIKitPresenterRemoveFromSuperview(handle);
    }
}

void placeSubview(id parent, id child, id sibling, uint32_t requestedIndex,
                  MosaicUIKitSubviewPlacement placement) {
    if (parent == nil || child == nil || parent == child || wouldCreateSubviewCycle(parent, child))
        return;
    NSMutableArray* children = mutableSubviews(parent, true);
    if ((placement == MOSAIC_UIKIT_SUBVIEW_ABOVE || placement == MOSAIC_UIKIT_SUBVIEW_BELOW) &&
        (sibling == nil || [children indexOfObjectIdenticalTo:sibling] == NSNotFound || sibling == child))
        return;

    detachSubviewState(child, false);
    children = mutableSubviews(parent, true);
    NSUInteger index = children.count;
    switch (placement) {
        case MOSAIC_UIKIT_SUBVIEW_BACK:
            index = 0;
            break;
        case MOSAIC_UIKIT_SUBVIEW_AT_INDEX:
            index = MIN(static_cast<NSUInteger>(requestedIndex), children.count);
            break;
        case MOSAIC_UIKIT_SUBVIEW_ABOVE:
        case MOSAIC_UIKIT_SUBVIEW_BELOW: {
            const NSUInteger siblingIndex = [children indexOfObjectIdenticalTo:sibling];
            if (siblingIndex == NSNotFound) return;
            index = siblingIndex + (placement == MOSAIC_UIKIT_SUBVIEW_ABOVE ? 1U : 0U);
            break;
        }
        case MOSAIC_UIKIT_SUBVIEW_FRONT:
            break;
    }
    [children insertObject:child atIndex:index];
    objc_setAssociatedObject(child, &gSuperviewKey, parent, OBJC_ASSOCIATION_ASSIGN);

    const MosaicUIKitHandle parentHandle = ensureViewHandle(parent, CGRectMake(0.0, 0.0, 0.0, 0.0));
    const MosaicUIKitHandle childHandle = ensureViewHandle(child, CGRectMake(0.0, 0.0, 0.0, 0.0));
    const MosaicUIKitHandle siblingHandle = sibling != nil ? presenterHandle(sibling) : 0;
    MosaicUIKitPresenterPlaceSubview(parentHandle, childHandle, siblingHandle,
                                     static_cast<size_t>(index), placement);
}

void viewAddSubview(id self, SEL, id child) {
    placeSubview(self, child, nil, 0, MOSAIC_UIKIT_SUBVIEW_FRONT);
}

void viewInsertSubviewAtIndex(id self, SEL, id child, uint32_t index) {
    placeSubview(self, child, nil, index, MOSAIC_UIKIT_SUBVIEW_AT_INDEX);
}

void viewInsertSubviewAbove(id self, SEL, id child, id sibling) {
    placeSubview(self, child, sibling, 0, MOSAIC_UIKIT_SUBVIEW_ABOVE);
}

void viewInsertSubviewBelow(id self, SEL, id child, id sibling) {
    placeSubview(self, child, sibling, 0, MOSAIC_UIKIT_SUBVIEW_BELOW);
}

void viewBringSubviewToFront(id self, SEL, id child) {
    if (objc_getAssociatedObject(child, &gSuperviewKey) != self) return;
    placeSubview(self, child, nil, 0, MOSAIC_UIKIT_SUBVIEW_FRONT);
}

void viewSendSubviewToBack(id self, SEL, id child) {
    if (objc_getAssociatedObject(child, &gSuperviewKey) != self) return;
    placeSubview(self, child, nil, 0, MOSAIC_UIKIT_SUBVIEW_BACK);
}

void viewExchangeSubviews(id self, SEL, uint32_t first, uint32_t second) {
    NSMutableArray* children = mutableSubviews(self, false);
    if (children == nil || first >= children.count || second >= children.count || first == second)
        return;
    [children exchangeObjectAtIndex:first withObjectAtIndex:second];
    const MosaicUIKitHandle parentHandle = presenterHandle(self);
    for (NSUInteger index = 0; index < children.count; ++index) {
        const MosaicUIKitHandle childHandle = presenterHandle(children[index]);
        if (parentHandle != 0 && childHandle != 0) {
            MosaicUIKitPresenterPlaceSubview(parentHandle, childHandle, 0, index,
                                             MOSAIC_UIKIT_SUBVIEW_AT_INDEX);
        }
    }
}

id viewSuperview(id self, SEL) {
    return objc_getAssociatedObject(self, &gSuperviewKey);
}

void viewSetHidden(id self, SEL, BOOL hidden) {
    objc_setAssociatedObject(self, &gHiddenKey, @(hidden), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (MosaicUIKitPresenterObjectKind(presenterHandle(self)) == MOSAIC_UIKIT_OBJECT_WINDOW) {
        if (hidden)
            MosaicUIKitPresenterHide(presenterHandle(self));
        else
            MosaicUIKitPresenterPresent(presenterHandle(self));
    }
}

BOOL viewIsHidden(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gHiddenKey);
    return value != nil ? value.boolValue : NO;
}

void viewSetOpaque(id self, SEL, BOOL opaque) {
    objc_setAssociatedObject(self, &gOpaqueKey, @(opaque), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

BOOL viewIsOpaque(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gOpaqueKey);
    return value != nil ? value.boolValue : YES;
}

void viewSetClearsContextBeforeDrawing(id self, SEL, BOOL clears) {
    objc_setAssociatedObject(self, &gClearsContextBeforeDrawingKey, @(clears),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

BOOL viewClearsContextBeforeDrawing(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gClearsContextBeforeDrawingKey);
    return value != nil ? value.boolValue : YES;
}

void viewSetAlpha(id self, SEL, double alpha) {
    objc_setAssociatedObject(self, &gAlphaKey, @(alpha), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    const MosaicUIKitHandle handle = presenterHandle(self);
    if (handle != 0)
        MosaicUIKitPresenterSetViewAlpha(handle, alpha);
}

double viewAlpha(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAlphaKey);
    return value != nil ? value.doubleValue : 1.0;
}

void viewSetTag(id self, SEL, NSInteger tag) {
    objc_setAssociatedObject(self, &gTagKey, @(tag), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

NSInteger viewTag(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gTagKey);
    return value != nil ? value.intValue : 0;
}

void viewSetBackgroundColor(id self, SEL, id color) {
    objc_setAssociatedObject(self, &gBackgroundColorKey, color, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    const MosaicUIKitHandle handle = presenterHandle(self);
    if (handle == 0 || color == nil)
        return;
    NSNumber* red = objc_getAssociatedObject(color, &gColorRedKey);
    NSNumber* green = objc_getAssociatedObject(color, &gColorGreenKey);
    NSNumber* blue = objc_getAssociatedObject(color, &gColorBlueKey);
    NSNumber* alpha = objc_getAssociatedObject(color, &gColorAlphaKey);
    MosaicUIKitPresenterSetViewBackgroundRGBA(handle, red != nil ? red.doubleValue : 0.0,
                                               green != nil ? green.doubleValue : 0.0,
                                               blue != nil ? blue.doubleValue : 0.0,
                                               alpha != nil ? alpha.doubleValue : 1.0);
}

id viewBackgroundColor(id self, SEL) {
    return objc_getAssociatedObject(self, &gBackgroundColorKey);
}

void viewSetAutoresizingMask(id self, SEL, uint32_t mask) {
    objc_setAssociatedObject(self, &gAutoresizingMaskKey, @(mask),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
uint32_t viewAutoresizingMask(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAutoresizingMaskKey);
    return value != nil ? value.unsignedIntegerValue : 0;
}
void viewSetUserInteractionEnabled(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gUserInteractionEnabledKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL viewUserInteractionEnabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gUserInteractionEnabledKey);
    return value == nil ? YES : value.boolValue;
}
void viewSetMultipleTouchEnabled(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gMultipleTouchEnabledKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL viewMultipleTouchEnabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gMultipleTouchEnabledKey);
    return value != nil ? value.boolValue : NO;
}
void viewSetExclusiveTouch(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gExclusiveTouchKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL viewExclusiveTouch(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gExclusiveTouchKey);
    return value != nil ? value.boolValue : NO;
}
void viewSetClipsToBounds(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gClipsToBoundsKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL viewClipsToBounds(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gClipsToBoundsKey);
    return value != nil ? value.boolValue : NO;
}
void viewSetContentMode(id self, SEL, int32_t mode) {
    objc_setAssociatedObject(self, &gContentModeKey, @(mode), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
int32_t viewContentMode(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gContentModeKey);
    return value != nil ? value.intValue : 0;
}
void viewSetAutoresizesSubviews(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gAutoresizesSubviewsKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL viewAutoresizesSubviews(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAutoresizesSubviewsKey);
    return value == nil ? YES : value.boolValue;
}
void viewAddGestureRecognizer(id self, SEL, id recognizer) {
    if (recognizer == nil)
        return;
    NSMutableArray* recognizers = objc_getAssociatedObject(self, &gGestureRecognizersKey);
    if (recognizers == nil) {
        recognizers = [NSMutableArray array];
        objc_setAssociatedObject(self, &gGestureRecognizersKey, recognizers,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (![recognizers containsObject:recognizer])
        [recognizers addObject:recognizer];
    objc_setAssociatedObject(recognizer, &gGestureViewKey, self, OBJC_ASSOCIATION_ASSIGN);
}
NSArray* viewGestureRecognizers(id self, SEL) {
    NSArray* recognizers = objc_getAssociatedObject(self, &gGestureRecognizersKey);
    return recognizers != nil ? [NSArray arrayWithArray:recognizers] : @[];
}
NSArray* viewSubviews(id self, SEL) {
    NSArray* children = mutableSubviews(self, false);
    // UIKit returns an immutable snapshot without transferring ownership.
    // arrayWithArray: preserves that contract under both ARC and MRC.
    return children != nil ? [NSArray arrayWithArray:children] : @[];
}

id viewWithTag(id self, SEL, NSInteger tag) {
    if (viewTag(self, nullptr) == tag)
        return self;
    for (id child in viewSubviews(self, nullptr)) {
        using FindFn = id (*)(id, SEL, NSInteger);
        if ([child respondsToSelector:sel_registerName("viewWithTag:")]) {
            id found = reinterpret_cast<FindFn>(objc_msgSend)(child, sel_registerName("viewWithTag:"), tag);
            if (found != nil)
                return found;
        } else if ([child respondsToSelector:sel_registerName("tag")]) {
            using TagFn = NSInteger (*)(id, SEL);
            if (reinterpret_cast<TagFn>(objc_msgSend)(child, sel_registerName("tag")) == tag)
                return child;
        }
    }
    return nil;
}

void viewRemoveFromSuperview(id self, SEL) {
    detachSubviewState(self, true);
}

void viewInvalidate(id, SEL) {
}

id labelInit(id self, SEL) {
    if (presenterHandle(self) == 0)
        setPresenterHandle(self, MosaicUIKitPresenterCreateLabel({}, ""));
    return self;
}

id labelInitWithFrame(id self, SEL, CGRect frame) {
    if (presenterHandle(self) == 0) {
        setPresenterHandle(self, MosaicUIKitPresenterCreateLabel(presenterRect(frame), ""));
    }
    return self;
}

void labelSetText(id self, SEL, id text) {
    objc_setAssociatedObject(self, &gTextKey, text, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    const char* utf8 = [text isKindOfClass:NSString.class] ? [(NSString*)text UTF8String] : "";
    MosaicUIKitPresenterSetLabelText(presenterHandle(self), utf8);
}

id labelText(id self, SEL) {
    return objc_getAssociatedObject(self, &gTextKey);
}
void labelSetTextAlignment(id self, SEL, int32_t value) {
    objc_setAssociatedObject(self, &gTextAlignmentKey, @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    MosaicUIKitPresenterSetLabelAlignment(presenterHandle(self), static_cast<uint64_t>(value));
}
int32_t labelTextAlignment(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gTextAlignmentKey);
    return value != nil ? value.integerValue : 0;
}
void labelSetTextColor(id self, SEL, id value) {
    objc_setAssociatedObject(self, &gTextColorKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    const MosaicUIKitHandle handle = presenterHandle(self);
    if (handle == 0 || value == nil)
        return;
    NSNumber* red = objc_getAssociatedObject(value, &gColorRedKey);
    NSNumber* green = objc_getAssociatedObject(value, &gColorGreenKey);
    NSNumber* blue = objc_getAssociatedObject(value, &gColorBlueKey);
    NSNumber* alpha = objc_getAssociatedObject(value, &gColorAlphaKey);
    MosaicUIKitPresenterSetLabelTextRGBA(handle, red != nil ? red.doubleValue : 0.0,
                                         green != nil ? green.doubleValue : 0.0,
                                         blue != nil ? blue.doubleValue : 0.0,
                                         alpha != nil ? alpha.doubleValue : 1.0);
}
id labelTextColor(id self, SEL) {
    return objc_getAssociatedObject(self, &gTextColorKey);
}
void labelSetFont(id self, SEL, id value) {
    objc_setAssociatedObject(self, &gFontKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id labelFont(id self, SEL) {
    return objc_getAssociatedObject(self, &gFontKey);
}
void labelSetNumberOfLines(id self, SEL, int32_t value) {
    objc_setAssociatedObject(self, &gNumberOfLinesKey, @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
int32_t labelNumberOfLines(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gNumberOfLinesKey);
    return value != nil ? value.integerValue : 1;
}
void labelSetShadowColor(id self, SEL, id value) {
    objc_setAssociatedObject(self, &gShadowColorKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id labelShadowColor(id self, SEL) {
    return objc_getAssociatedObject(self, &gShadowColorKey);
}
void labelSetShadowOffset(id self, SEL, CGSize value) {
    objc_setAssociatedObject(self, &gShadowOffsetKey,
                             [NSValue valueWithSize:NSSizeFromCGSize(value)],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
CGSize labelShadowOffset(id self, SEL) {
    NSValue* value = objc_getAssociatedObject(self, &gShadowOffsetKey);
    return value != nil ? NSSizeToCGSize(value.sizeValue) : CGSizeZero;
}
void labelSetLineBreakMode(id self, SEL, int32_t value) {
    objc_setAssociatedObject(self, &gLineBreakModeKey, @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
int32_t labelLineBreakMode(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gLineBreakModeKey);
    return value != nil ? value.intValue : 0;
}
void labelSetAdjustsFontSize(id self, SEL, BOOL value) {
    objc_setAssociatedObject(self, &gAdjustsFontSizeKey, @(value),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL labelAdjustsFontSize(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAdjustsFontSizeKey);
    return value != nil && value.boolValue;
}
void labelSizeToFit(id, SEL) {
}

id windowInit(id self, SEL) {
    if (presenterHandle(self) == 0) {
        setPresenterHandle(self, MosaicUIKitPresenterCreateWindow({0.0, 0.0, 320.0, 568.0}));
    }
    return self;
}

id windowInitWithFrame(id self, SEL, CGRect frame) {
    if (presenterHandle(self) == 0) {
        setPresenterHandle(self, MosaicUIKitPresenterCreateWindow(presenterRect(frame)));
    }
    return self;
}

void windowSetRootViewController(id self, SEL, id controller) {
    // Match UIKit's lazy controller semantics: assigning the root must not
    // materialize its entire view tree before makeKeyAndVisible.
    objc_setAssociatedObject(self, &gRootViewControllerKey, controller,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id windowRootViewController(id self, SEL) {
    return objc_getAssociatedObject(self, &gRootViewControllerKey);
}

void windowMakeKeyAndVisible(id self, SEL) {
    gKeyWindow = self;
    // Order the native window before loading guest controller views. A real
    // UIKit window becomes visible independently from potentially expensive
    // viewDidLoad work performed by its root controller.
    MosaicUIKitPresenterPresent(presenterHandle(self));
    objc_setAssociatedObject(self, &gHiddenKey, @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    id controller = objc_getAssociatedObject(self, &gRootViewControllerKey);
    if (controller == nil)
        return;
    id view = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(controller, sel_registerName("view"));
    if (view != nil && viewSuperview(view, nullptr) == nil)
        viewAddSubview(self, nullptr, view);
}

BOOL windowIsKeyWindow(id self, SEL) {
    return self == gKeyWindow;
}

id controllerInit(id self, SEL) {
    return self;
}

id controllerView(id self, SEL) {
    id view = objc_getAssociatedObject(self, &gViewControllerViewKey);
    if (view != nil)
        return view;
    Class viewClass = objc_getClass("UIView");
    if (viewClass == Nil)
        return nil;
    id allocated =
        reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)viewClass, sel_registerName("alloc"));
    const CGRect frame = CGRectMake(0.0, 0.0, 320.0, 568.0);
    view = reinterpret_cast<id (*)(id, SEL, CGRect)>(objc_msgSend)(
        allocated, sel_registerName("initWithFrame:"), frame);
    objc_setAssociatedObject(self, &gViewControllerViewKey, view,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    // UIKit invokes viewDidLoad exactly once when a controller's view is first
    // materialized. Queue the guest callback; Legacy32 re-enters ARM32 only
    // after the current native Objective-C invocation has unwound.
    enqueueGuestLifecycle(self, "viewDidLoad");
    return view;
}

void controllerSetView(id self, SEL, id view) {
    objc_setAssociatedObject(self, &gViewControllerViewKey, view,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

void controllerSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id controllerTitle(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleKey);
}

int32_t controllerInterfaceOrientation(id, SEL) {
    if (gSharedApplication != nil) {
        NSNumber* value = objc_getAssociatedObject(gSharedApplication, &gStatusBarOrientationKey);
        if (value != nil)
            return value.intValue;
    }
    return 1; // UIInterfaceOrientationPortrait
}
BOOL controllerShouldAutorotate(id, SEL) {
    return YES;
}
BOOL controllerShouldAutorotateToInterfaceOrientation(id, SEL, int32_t) {
    return YES;
}
uint32_t controllerSupportedInterfaceOrientations(id, SEL) {
    return 0x1eU; // UIInterfaceOrientationMaskAll
}
int32_t controllerPreferredInterfaceOrientation(id self, SEL command) {
    return controllerInterfaceOrientation(self, command);
}
void controllerRotationNoop(id, SEL, int32_t) {
}
void controllerRotationDurationNoop(id, SEL, int32_t, double) {
}
void controllerSetNeedsOrientationUpdate(id, SEL) {
}

void controllerSetTabBarItem(id self, SEL, id item) {
    objc_setAssociatedObject(self, &gTabBarItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id controllerTabBarItem(id self, SEL) {
    return objc_getAssociatedObject(self, &gTabBarItemKey);
}

id controllerNavigationItem(id self, SEL) {
    id item = objc_getAssociatedObject(self, &gNavigationItemKey);
    if (item != nil)
        return item;
    Class cls = objc_getClass("UINavigationItem");
    if (cls == Nil)
        return nil;
    item = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)cls, sel_registerName("new"));
    objc_setAssociatedObject(self, &gNavigationItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return item;
}
id controllerNavigationController(id self, SEL) {
    return objc_getAssociatedObject(self, &gNavigationControllerKey);
}

id controllerPresentedViewController(id self, SEL) {
    return objc_getAssociatedObject(self, &gPresentedViewControllerKey);
}

id controllerPresentingViewController(id self, SEL) {
    return objc_getAssociatedObject(self, &gPresentingViewControllerKey);
}

void controllerPresent(id self, SEL, id controller, BOOL, void* completion) {
    (void)completion;
    if (controller == nil || controller == self)
        return;
    id previous = objc_getAssociatedObject(self, &gPresentedViewControllerKey);
    if (previous != nil && previous != controller) {
        id previousView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
            previous, sel_registerName("view"));
        if (previousView != nil)
            viewRemoveFromSuperview(previousView, nullptr);
        objc_setAssociatedObject(previous, &gPresentingViewControllerKey, nil,
                                 OBJC_ASSOCIATION_ASSIGN);
    }
    objc_setAssociatedObject(self, &gPresentedViewControllerKey, controller,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(controller, &gPresentingViewControllerKey, self,
                             OBJC_ASSOCIATION_ASSIGN);
    id parentView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(self, sel_registerName("view"));
    id childView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(controller, sel_registerName("view"));
    if (parentView != nil && childView != nil && viewSuperview(childView, nullptr) == nil)
        viewAddSubview(parentView, nullptr, childView);
}

void controllerDismiss(id self, SEL, BOOL, void* completion) {
    (void)completion;
    id presenting = objc_getAssociatedObject(self, &gPresentingViewControllerKey);
    id dismissed = self;
    if (presenting == nil) {
        id presented = objc_getAssociatedObject(self, &gPresentedViewControllerKey);
        if (presented == nil)
            return;
        dismissed = presented;
        presenting = self;
    }
    id dismissedView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
        dismissed, sel_registerName("view"));
    if (dismissedView != nil)
        viewRemoveFromSuperview(dismissedView, nullptr);
    objc_setAssociatedObject(presenting, &gPresentedViewControllerKey, nil,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(dismissed, &gPresentingViewControllerKey, nil,
                             OBJC_ASSOCIATION_ASSIGN);
}

NSArray* navigationControllers(id self) {
    NSArray* controllers = objc_getAssociatedObject(self, &gNavigationControllersKey);
    return controllers != nil ? controllers : @[];
}

id navigationInitWithRootViewController(id self, SEL, id root) {
    NSArray* controllers = root != nil ? @[ root ] : @[];
    objc_setAssociatedObject(self, &gNavigationControllersKey, controllers,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (root != nil)
        objc_setAssociatedObject(root, &gNavigationControllerKey, self, OBJC_ASSOCIATION_ASSIGN);
    return self;
}

id navigationControllerView(id self, SEL) {
    id container = controllerView(self, nullptr);
    id root = navigationControllers(self).lastObject;
    if (container == nil || root == nil)
        return container;
    id child = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(root, sel_registerName("view"));
    if (child != nil && viewSuperview(child, nullptr) == nil)
        viewAddSubview(container, nullptr, child);
    return container;
}

id navigationTopViewController(id self, SEL) {
    return navigationControllers(self).lastObject;
}
id navigationVisibleViewController(id self, SEL) {
    return navigationTopViewController(self, nullptr);
}
id navigationViewControllers(id self, SEL) {
    return navigationControllers(self);
}

id navigationBar(id self, SEL) {
    id bar = objc_getAssociatedObject(self, &gNavigationBarKey);
    if (bar != nil)
        return bar;
    Class cls = objc_getClass("UINavigationBar");
    if (cls == Nil)
        return nil;
    bar = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)cls, sel_registerName("alloc"));
    bar = reinterpret_cast<id (*)(id, SEL, CGRect)>(objc_msgSend)(
        bar, sel_registerName("initWithFrame:"), CGRectMake(0.0, 0.0, 320.0, 44.0));
    objc_setAssociatedObject(self, &gNavigationBarKey, bar, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    id container = controllerView(self, nullptr);
    if (container != nil && bar != nil)
        viewAddSubview(container, nullptr, bar);
    return bar;
}

void barSetTintColor(id self, SEL, id color) {
    objc_setAssociatedObject(self, &gTintColorKey, color, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id barTintColor(id self, SEL) {
    return objc_getAssociatedObject(self, &gTintColorKey);
}
void barSetStyle(id self, SEL, int32_t style) {
    objc_setAssociatedObject(self, &gBarStyleKey, @(style), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
int32_t barStyle(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gBarStyleKey);
    return value != nil ? value.integerValue : 0;
}
void barSetBackgroundImage(id self, SEL, id image, int32_t) {
    objc_setAssociatedObject(self, &gBackgroundImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
void barSetTitleTextAttributes(id self, SEL, id attributes) {
    objc_setAssociatedObject(self, &gTitleTextAttributesKey, attributes,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id barTitleTextAttributes(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleTextAttributesKey);
}

void navigationSetViewControllers(id self, SEL, id controllers) {
    NSArray* value = [controllers isKindOfClass:NSArray.class] ? controllers : @[];
    objc_setAssociatedObject(self, &gNavigationControllersKey, value,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    for (id controller in value)
        objc_setAssociatedObject(controller, &gNavigationControllerKey, self,
                                 OBJC_ASSOCIATION_ASSIGN);
}

void navigationPushViewController(id self, SEL, id controller, BOOL) {
    if (controller == nil)
        return;
    NSArray* old = navigationControllers(self);
    objc_setAssociatedObject(self, &gNavigationControllersKey, [old arrayByAddingObject:controller],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(controller, &gNavigationControllerKey, self, OBJC_ASSOCIATION_ASSIGN);
}

id navigationPopViewController(id self, SEL, BOOL) {
    NSArray* old = navigationControllers(self);
    if (old.count <= 1)
        return nil;
    id popped = old.lastObject;
    objc_setAssociatedObject(self, &gNavigationControllersKey,
                             [old subarrayWithRange:NSMakeRange(0, old.count - 1)],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return popped;
}

id navigationItemInit(id self, SEL) {
    return self;
}
void navigationItemSetLeft(id self, SEL, id item) {
    objc_setAssociatedObject(self, &gLeftBarButtonItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemLeft(id self, SEL) {
    return objc_getAssociatedObject(self, &gLeftBarButtonItemKey);
}
void navigationItemSetRight(id self, SEL, id item) {
    objc_setAssociatedObject(self, &gRightBarButtonItemKey, item,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemRight(id self, SEL) {
    return objc_getAssociatedObject(self, &gRightBarButtonItemKey);
}
void navigationItemSetLeftItems(id self, SEL, id items) {
    objc_setAssociatedObject(self, &gLeftBarButtonItemsKey, items,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemLeftItems(id self, SEL) {
    return objc_getAssociatedObject(self, &gLeftBarButtonItemsKey);
}
void navigationItemSetRightItems(id self, SEL, id items) {
    objc_setAssociatedObject(self, &gRightBarButtonItemsKey, items,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemRightItems(id self, SEL) {
    return objc_getAssociatedObject(self, &gRightBarButtonItemsKey);
}
void navigationItemSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemTitle(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleKey);
}

id barButtonInitSystem(id self, SEL, int32_t systemItem, id target, SEL action) {
    objc_setAssociatedObject(self, &gStyleKey, @(systemItem), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &gActionKey, NSStringFromSelector(action),
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    return self;
}
id barButtonInitImage(id self, SEL, id image, int32_t style, id target, SEL action) {
    objc_setAssociatedObject(self, &gImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gStyleKey, @(style), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &gActionKey, NSStringFromSelector(action),
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    return self;
}

id barButtonInitTitle(id self, SEL, id title, int32_t style, id target, SEL action) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gStyleKey, @(style), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &gActionKey, NSStringFromSelector(action),
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    return self;
}
void barButtonSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id barButtonTitle(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleKey);
}
void barButtonSetEnabled(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gEnabledKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL barButtonEnabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gEnabledKey);
    return value == nil ? YES : value.boolValue;
}

id scrollInitWithFrame(id self, SEL cmd, CGRect frame) {
    return viewInitWithFrame(self, cmd, frame);
}
void scrollSetAlwaysBounceVertical(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gAlwaysBounceVerticalKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL scrollAlwaysBounceVertical(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAlwaysBounceVerticalKey);
    return value != nil && value.boolValue;
}

struct HostUIEdgeInsets {
    double top;
    double left;
    double bottom;
    double right;
};

template <typename T>
void setStructAssociation(id self, const void* key, const T& value) {
    NSValue* wrapped = [NSValue value:&value withObjCType:@encode(T)];
    objc_setAssociatedObject(self, key, wrapped, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
template <typename T>
T structAssociation(id self, const void* key) {
    T value{};
    NSValue* wrapped = objc_getAssociatedObject(self, key);
    if (wrapped != nil && strcmp(wrapped.objCType, @encode(T)) == 0)
        [wrapped getValue:&value size:sizeof(value)];
    return value;
}

void scrollSetAlwaysBounceHorizontal(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gAlwaysBounceHorizontalKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL scrollAlwaysBounceHorizontal(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAlwaysBounceHorizontalKey);
    return value != nil && value.boolValue;
}
void scrollSetContentInset(id self, SEL, HostUIEdgeInsets value) {
    setStructAssociation(self, &gContentInsetKey, value);
}
HostUIEdgeInsets scrollContentInset(id self, SEL) {
    return structAssociation<HostUIEdgeInsets>(self, &gContentInsetKey);
}
void scrollSetIndicatorInsets(id self, SEL, HostUIEdgeInsets value) {
    setStructAssociation(self, &gScrollIndicatorInsetsKey, value);
}
HostUIEdgeInsets scrollIndicatorInsets(id self, SEL) {
    return structAssociation<HostUIEdgeInsets>(self, &gScrollIndicatorInsetsKey);
}
void scrollSetContentOffset(id self, SEL, CGPoint value) {
    setStructAssociation(self, &gContentOffsetKey, value);
}
CGPoint scrollContentOffset(id self, SEL) {
    return structAssociation<CGPoint>(self, &gContentOffsetKey);
}
void scrollSetContentOffsetAnimated(id self, SEL, CGPoint value, BOOL) {
    scrollSetContentOffset(self, nullptr, value);
}
void scrollSetContentSize(id self, SEL, CGSize value) {
    setStructAssociation(self, &gContentSizeKey, value);
}
CGSize scrollContentSize(id self, SEL) {
    return structAssociation<CGSize>(self, &gContentSizeKey);
}
void scrollSetEnabled(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gScrollEnabledKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL scrollEnabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gScrollEnabledKey);
    return value == nil ? YES : value.boolValue;
}
void scrollSetShowsHorizontal(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gShowsHorizontalScrollIndicatorKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL scrollShowsHorizontal(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gShowsHorizontalScrollIndicatorKey);
    return value == nil ? YES : value.boolValue;
}
void scrollSetShowsVertical(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gShowsVerticalScrollIndicatorKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL scrollShowsVertical(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gShowsVerticalScrollIndicatorKey);
    return value == nil ? YES : value.boolValue;
}
void scrollRectToVisible(id, SEL, CGRect, BOOL) {
}

id gestureInitTarget(id self, SEL, id target, SEL action) {
    objc_setAssociatedObject(self, &gTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &gActionKey, NSStringFromSelector(action),
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    return self;
}
void gestureSetDelegate(id self, SEL, id delegate) {
    objc_setAssociatedObject(self, &gDelegateKey, delegate, OBJC_ASSOCIATION_ASSIGN);
}
id gestureDelegate(id self, SEL) {
    return objc_getAssociatedObject(self, &gDelegateKey);
}
id gestureView(id self, SEL) {
    return objc_getAssociatedObject(self, &gGestureViewKey);
}
int32_t gestureState(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gGestureStateKey);
    return value != nil ? value.integerValue : 0;
}
void gestureSetEnabled(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gGestureEnabledKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL gestureEnabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gGestureEnabledKey);
    return value == nil ? YES : value.boolValue;
}
void gestureSetTouchesRequired(id self, SEL, uint32_t count) {
    objc_setAssociatedObject(self, &gGestureTouchesRequiredKey, @(count), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
uint32_t gestureTouchesRequired(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gGestureTouchesRequiredKey);
    return value != nil ? value.unsignedIntValue : 1U;
}
void gestureSetTapsRequired(id self, SEL, uint32_t count) {
    objc_setAssociatedObject(self, &gGestureTapsRequiredKey, @(count), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
uint32_t gestureTapsRequired(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gGestureTapsRequiredKey);
    return value != nil ? value.unsignedIntValue : 1U;
}
void gestureSetDirection(id self, SEL, uint32_t direction) {
    objc_setAssociatedObject(self, &gGestureDirectionKey, @(direction), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
uint32_t gestureDirection(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gGestureDirectionKey);
    return value != nil ? value.unsignedIntValue : 1U;
}
void longPressSetDuration(id self, SEL, double duration) {
    objc_setAssociatedObject(self, &gMinimumPressDurationKey, @(duration),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id activityInitStyle(id self, SEL, int32_t) {
    viewInit(self, nullptr);
    return self;
}
void activitySetHides(id self, SEL, BOOL value) {
    objc_setAssociatedObject(self, &gHidesWhenStoppedKey, @(value),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
void activityStart(id self, SEL) {
    objc_setAssociatedObject(self, &gAnimatingKey, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
void activityStop(id self, SEL) {
    objc_setAssociatedObject(self, &gAnimatingKey, @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL activityAnimating(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAnimatingKey);
    return value != nil && value.boolValue;
}

id fontSystem(id receiver, SEL) {
    return reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(receiver, sel_registerName("new"));
}
id fontSystemSize(id receiver, SEL, double) {
    return fontSystem(receiver, nullptr);
}

id tabBarItemInit(id self, SEL, id title, id image, int32_t tag) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gTagKey, @(tag), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return self;
}

void tabBarItemSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id tabBarItemTitle(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleKey);
}
void tabBarItemSetImage(id self, SEL, id image) {
    objc_setAssociatedObject(self, &gImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id tabBarItemImage(id self, SEL) {
    return objc_getAssociatedObject(self, &gImageKey);
}
void tabBarItemSetBadgeValue(id self, SEL, id value) {
    objc_setAssociatedObject(self, &gBadgeValueKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id tabBarItemBadgeValue(id self, SEL) {
    return objc_getAssociatedObject(self, &gBadgeValueKey);
}
int32_t tabBarItemTag(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gTagKey);
    return value != nil ? value.integerValue : 0;
}

id tabControllerTabBar(id self, SEL) {
    id tabBar = objc_getAssociatedObject(self, &gTabBarKey);
    if (tabBar != nil)
        return tabBar;
    Class cls = objc_getClass("UITabBar");
    if (cls == Nil)
        return nil;
    tabBar = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)cls, sel_registerName("new"));
    objc_setAssociatedObject(self, &gTabBarKey, tabBar, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return tabBar;
}

void tabControllerSetViewControllers(id self, SEL, id controllers) {
    NSArray* value = [controllers isKindOfClass:NSArray.class] ? controllers : @[];
    objc_setAssociatedObject(self, &gViewControllersKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id tabControllerView(id self, SEL) {
    id container = controllerView(self, nullptr);
    NSArray* controllers = objc_getAssociatedObject(self, &gViewControllersKey);
    if (![controllers isKindOfClass:NSArray.class])
        controllers = @[];
    NSNumber* selectedValue = objc_getAssociatedObject(self, &gSelectedIndexKey);
    const uint32_t selected = selectedValue != nil ? selectedValue.unsignedIntValue : 0U;
    if (container == nil || selected >= controllers.count)
        return container;
    id controller = controllers[selected];
    id child = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(controller, sel_registerName("view"));
    if (child != nil && viewSuperview(child, nullptr) == nil)
        viewAddSubview(container, nullptr, child);
    return container;
}

id tabControllerViewControllers(id self, SEL) {
    id value = objc_getAssociatedObject(self, &gViewControllersKey);
    return value != nil ? value : @[];
}

void tabControllerSetSelectedIndex(id self, SEL, uint32_t index) {
    objc_setAssociatedObject(self, &gSelectedIndexKey, @(index), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
uint32_t tabControllerSelectedIndex(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gSelectedIndexKey);
    return value != nil ? value.unsignedIntegerValue : 0;
}

id objectFactory(id receiver, SEL) {
    return reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(receiver, sel_registerName("new"));
}
id objectFactoryRect(id receiver, SEL, CGRect) {
    return objectFactory(receiver, nullptr);
}
id objectFactoryRoundedRect(id receiver, SEL, CGRect, double) {
    return objectFactory(receiver, nullptr);
}

id alertControllerFactory(id receiver, SEL, id title, id message, int32_t style) {
    id alert = objectFactory(receiver, nullptr);
    if (alert == nil)
        return nil;
    objc_setAssociatedObject(alert, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(alert, &gAlertMessageKey, message, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(alert, &gStyleKey, @(style), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(alert, &gAlertActionsKey, [NSMutableArray array],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return alert;
}

void alertControllerAddAction(id self, SEL, id action) {
    if (action == nil)
        return;
    NSMutableArray* actions = objc_getAssociatedObject(self, &gAlertActionsKey);
    if (actions == nil) {
        actions = [NSMutableArray array];
        objc_setAssociatedObject(self, &gAlertActionsKey, actions,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    [actions addObject:action];
}

id alertControllerActions(id self, SEL) {
    id actions = objc_getAssociatedObject(self, &gAlertActionsKey);
    return actions != nil ? actions : @[];
}

id alertControllerMessage(id self, SEL) {
    return objc_getAssociatedObject(self, &gAlertMessageKey);
}

id alertControllerView(id self, SEL) {
    id existing = objc_getAssociatedObject(self, &gViewControllerViewKey);
    if (existing != nil)
        return existing;

    Class viewClass = objc_getClass("UIView");
    Class labelClass = objc_getClass("UILabel");
    if (viewClass == Nil || labelClass == Nil)
        return nil;

    auto newView = [&](CGRect frame) -> id {
        id object = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
            (id)viewClass, sel_registerName("alloc"));
        return reinterpret_cast<id (*)(id, SEL, CGRect)>(objc_msgSend)(
            object, sel_registerName("initWithFrame:"), frame);
    };
    auto newLabel = [&](CGRect frame, id text, id parent, bool accent) -> id {
        id label = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
            (id)labelClass, sel_registerName("alloc"));
        label = reinterpret_cast<id (*)(id, SEL, CGRect)>(objc_msgSend)(
            label, sel_registerName("initWithFrame:"), frame);
        labelSetText(label, nullptr, text);
        labelSetTextAlignment(label, nullptr, 1);
        labelSetNumberOfLines(label, nullptr, 0);
        const MosaicUIKitHandle handle = presenterHandle(label);
        if (accent)
            MosaicUIKitPresenterSetLabelTextRGBA(handle, 0.20, 0.55, 1.0, 1.0);
        else
            MosaicUIKitPresenterSetLabelTextRGBA(handle, 0.96, 0.96, 0.98, 1.0);
        viewAddSubview(parent, nullptr, label);
        return label;
    };

    id overlay = newView(CGRectMake(0.0, 0.0, 320.0, 568.0));
    if (overlay == nil)
        return nil;
    objc_setAssociatedObject(self, &gViewControllerViewKey, overlay,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    MosaicUIKitPresenterSetViewBackgroundRGBA(presenterHandle(overlay), 0.0, 0.0, 0.0, 0.45);

    id panel = newView(CGRectMake(20.0, 159.0, 280.0, 250.0));
    if (panel == nil)
        return overlay;
    MosaicUIKitPresenterSetViewBackgroundRGBA(presenterHandle(panel), 0.12, 0.13, 0.15, 0.98);
    viewAddSubview(overlay, nullptr, panel);

    id title = objc_getAssociatedObject(self, &gTitleKey);
    id message = objc_getAssociatedObject(self, &gAlertMessageKey);
    newLabel(CGRectMake(16.0, 16.0, 248.0, 34.0), title, panel, false);
    newLabel(CGRectMake(16.0, 56.0, 248.0, 116.0), message, panel, false);

    NSArray* actions = objc_getAssociatedObject(self, &gAlertActionsKey);
    id firstAction = [actions isKindOfClass:NSArray.class] && actions.count != 0 ? actions[0] : nil;
    id actionTitle = firstAction != nil ? objc_getAssociatedObject(firstAction, &gTitleKey) : @"OK";
    id actionHitView = newView(CGRectMake(16.0, 190.0, 248.0, 44.0));
    if (actionHitView != nil) {
        if (firstAction != nil)
            objc_setAssociatedObject(actionHitView, &gAlertActionKey, firstAction,
                                     OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(actionHitView, &gAlertControllerKey, self,
                                 OBJC_ASSOCIATION_ASSIGN);
        viewAddSubview(panel, nullptr, actionHitView);
        newLabel(CGRectMake(0.0, 0.0, 248.0, 44.0), actionTitle, actionHitView, true);
    }

    const char* titleText = [title isKindOfClass:NSString.class] ? [(NSString*)title UTF8String] : "";
    const char* messageText = [message isKindOfClass:NSString.class] ? [(NSString*)message UTF8String] : "";
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr, "[legacy32-uikit] alert title=%s message=%s actions=%lu\n",
                     titleText, messageText, static_cast<unsigned long>(actions.count));
    }
    return overlay;
}

id alertActionFactory(id receiver, SEL, id title, int32_t style, void* guestHandler) {
    id action = objectFactory(receiver, nullptr);
    if (action == nil)
        return nil;
    objc_setAssociatedObject(action, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(action, &gStyleKey, @(style), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(action, &gEnabledKey, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (guestHandler != nullptr) {
        const uintptr_t raw = reinterpret_cast<uintptr_t>(guestHandler);
        objc_setAssociatedObject(action, &gAlertHandlerKey, @(raw),
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return action;
}

id alertActionTitle(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleKey);
}

int32_t alertActionStyle(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gStyleKey);
    return value != nil ? value.intValue : 0;
}

id imageStoreHostImage(id self, NSImage* image) {
    if (self == nil || image == nil)
        return nil;
    objc_setAssociatedObject(self, &gHostImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return self;
}
NSImage* imageHostImage(id self) {
    return (NSImage*)objc_getAssociatedObject(self, &gHostImageKey);
}
id imageWithContentsOfFile(id receiver, SEL, id pathObject) {
    if (![pathObject isKindOfClass:NSString.class])
        return nil;
    NSImage* host = [[[NSImage alloc] initWithContentsOfFile:(NSString*)pathObject] autorelease];
    if (host == nil)
        return nil;
    return imageStoreHostImage(objectFactory(receiver, nullptr), host);
}
id imageWithData(id receiver, SEL, id dataObject) {
    if (![dataObject isKindOfClass:NSData.class])
        return nil;
    NSImage* host = [[[NSImage alloc] initWithData:(NSData*)dataObject] autorelease];
    return host != nil ? imageStoreHostImage(objectFactory(receiver, nullptr), host) : nil;
}
id imageWithDataScale(id receiver, SEL, id dataObject, double) {
    return imageWithData(receiver, nullptr, dataObject);
}
id imageWithCGImage(id receiver, SEL, void* cgImage) {
    if (cgImage == nullptr)
        return nil;
    NSImage* host = [[[NSImage alloc] initWithCGImage:(CGImageRef)cgImage size:NSZeroSize] autorelease];
    return imageStoreHostImage(objectFactory(receiver, nullptr), host);
}
id imageWithCGImageScaleOrientation(id receiver, SEL, void* cgImage, double, int32_t) {
    return imageWithCGImage(receiver, nullptr, cgImage);
}
double imageScale(id, SEL) { return 1.0; }
CGSize imageSize(id self, SEL) {
    NSImage* host = imageHostImage(self);
    return host != nil ? CGSizeMake(host.size.width, host.size.height) : CGSizeZero;
}
void* imageCGImage(id self, SEL) {
    NSImage* host = imageHostImage(self);
    if (host == nil) return nullptr;
    NSRect proposed = NSMakeRect(0, 0, std::max(1.0, host.size.width), std::max(1.0, host.size.height));
    return (void*)[host CGImageForProposedRect:&proposed context:nil hints:nil];
}
id imageStretchable(id self, SEL, int32_t, int32_t) { return self; }
id imageInitContentsOfFile(id self, SEL, id pathObject) {
    if (![pathObject isKindOfClass:NSString.class]) return nil;
    NSImage* host = [[[NSImage alloc] initWithContentsOfFile:(NSString*)pathObject] autorelease];
    return imageStoreHostImage(self, host);
}
id imageInitData(id self, SEL, id dataObject) {
    if (![dataObject isKindOfClass:NSData.class]) return nil;
    NSImage* host = [[[NSImage alloc] initWithData:(NSData*)dataObject] autorelease];
    return imageStoreHostImage(self, host);
}
id imageInitDataScale(id self, SEL, id dataObject, double) { return imageInitData(self, nullptr, dataObject); }
void imageDrawInRect(id, SEL, CGRect) {}
void pathPoint(id, SEL, CGPoint) {
}
void pathVoid(id, SEL) {
}
void pathSetDouble(id, SEL, double) {
}
void pathSetInteger(id, SEL, int32_t) {
}

id applicationSharedApplication(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] { gSharedApplication = [[receiver alloc] init]; });
    return gSharedApplication;
}

id applicationKeyWindow(id, SEL) {
    return gKeyWindow;
}
id applicationWindows(id, SEL) {
    return gKeyWindow != nil ? @[ gKeyWindow ] : @[];
}
void applicationSetDelegate(id self, SEL, id delegate) {
    objc_setAssociatedObject(self, &gApplicationDelegateKey, delegate, OBJC_ASSOCIATION_ASSIGN);
}
id applicationDelegate(id self, SEL) {
    return objc_getAssociatedObject(self, &gApplicationDelegateKey);
}

void applicationSetStatusBarHidden(id self, SEL, BOOL hidden, int32_t animation) {
    objc_setAssociatedObject(self, &gStatusBarHiddenKey, @(hidden), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gStatusBarAnimationKey, @(animation), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL applicationStatusBarHidden(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gStatusBarHiddenKey);
    return value != nil ? value.boolValue : NO;
}
void applicationSetStatusBarOrientation(id self, SEL, int32_t orientation) {
    objc_setAssociatedObject(self, &gStatusBarOrientationKey, @(orientation),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
int32_t applicationStatusBarOrientation(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gStatusBarOrientationKey);
    return value != nil ? value.intValue : 1; // UIInterfaceOrientationPortrait
}
void applicationSetIdleTimerDisabled(id self, SEL, BOOL disabled) {
    objc_setAssociatedObject(self, &gIdleTimerDisabledKey, @(disabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL applicationIdleTimerDisabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gIdleTimerDisabledKey);
    return value != nil ? value.boolValue : NO;
}
BOOL applicationOpenURL(id, SEL, id) {
    // Keep guest URL requests deterministic and side-effect free. A future
    // frontend policy may broker them to Mosaic's browser after user consent.
    return NO;
}

id makeColor(id receiver, float red, float green, float blue, float alpha) {
    id color = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(receiver, sel_registerName("new"));
    if (color != nil) {
        objc_setAssociatedObject(color, &gColorRedKey, @(red), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(color, &gColorGreenKey, @(green), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(color, &gColorBlueKey, @(blue), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(color, &gColorAlphaKey, @(alpha), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return color;
}

id colorSingleton(id receiver, SEL selector) {
    const char* name = selector != nullptr ? sel_getName(selector) : "";
    if (strcmp(name, "blackColor") == 0) return makeColor(receiver, 0, 0, 0, 1);
    if (strcmp(name, "darkGrayColor") == 0) return makeColor(receiver, 1.0f/3, 1.0f/3, 1.0f/3, 1);
    if (strcmp(name, "lightGrayColor") == 0) return makeColor(receiver, 2.0f/3, 2.0f/3, 2.0f/3, 1);
    if (strcmp(name, "whiteColor") == 0) return makeColor(receiver, 1, 1, 1, 1);
    if (strcmp(name, "grayColor") == 0) return makeColor(receiver, 0.5f, 0.5f, 0.5f, 1);
    if (strcmp(name, "redColor") == 0) return makeColor(receiver, 1, 0, 0, 1);
    if (strcmp(name, "greenColor") == 0) return makeColor(receiver, 0, 1, 0, 1);
    if (strcmp(name, "blueColor") == 0) return makeColor(receiver, 0, 0, 1, 1);
    if (strcmp(name, "cyanColor") == 0) return makeColor(receiver, 0, 1, 1, 1);
    if (strcmp(name, "yellowColor") == 0) return makeColor(receiver, 1, 1, 0, 1);
    if (strcmp(name, "magentaColor") == 0) return makeColor(receiver, 1, 0, 1, 1);
    if (strcmp(name, "orangeColor") == 0) return makeColor(receiver, 1, 0.5f, 0, 1);
    if (strcmp(name, "purpleColor") == 0) return makeColor(receiver, 0.5f, 0, 0.5f, 1);
    if (strcmp(name, "brownColor") == 0) return makeColor(receiver, 0.6f, 0.4f, 0.2f, 1);
    if (strcmp(name, "clearColor") == 0) return makeColor(receiver, 0, 0, 0, 0);
    if (strcmp(name, "lightTextColor") == 0) return makeColor(receiver, 1, 1, 1, 0.6f);
    if (strcmp(name, "darkTextColor") == 0) return makeColor(receiver, 0, 0, 0, 1);
    return makeColor(receiver, 0.94f, 0.94f, 0.96f, 1);
}

id colorWithRGBA(id receiver, SEL, float red, float green, float blue, float alpha) {
    return makeColor(receiver, red, green, blue, alpha);
}

id colorWithWhite(id receiver, SEL, float white, float alpha) {
    return makeColor(receiver, white, white, white, alpha);
}

id colorWithPatternImage(id receiver, SEL, id) {
    return makeColor(receiver, 0, 0, 0, 1);
}

id colorWithAlphaComponent(id self, SEL, float alpha) {
    NSNumber* red = objc_getAssociatedObject(self, &gColorRedKey);
    NSNumber* green = objc_getAssociatedObject(self, &gColorGreenKey);
    NSNumber* blue = objc_getAssociatedObject(self, &gColorBlueKey);
    Class cls = object_getClass(self);
    return makeColor((id)cls, red != nil ? red.floatValue : 0.0f,
                     green != nil ? green.floatValue : 0.0f,
                     blue != nil ? blue.floatValue : 0.0f, alpha);
}

void colorSetFill(id, SEL) {
}
void colorSetStroke(id, SEL) {
}
void* colorCGColor(id, SEL) {
    return reinterpret_cast<void*>(uintptr_t{1});
}

id deviceCurrentDevice(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] { gCurrentDevice = [[receiver alloc] init]; });
    return gCurrentDevice;
}

id deviceSystemName(id, SEL) {
    return constantString(@"iOS");
}
id deviceSystemVersion(id, SEL) {
    const char* configured = std::getenv("MOSAIC_LEGACY32_IOS_VERSION");
    if (configured != nullptr && configured[0] != '\0')
        return [NSString stringWithUTF8String:configured];
    return constantString(@"10.3.4");
}
id deviceModel(id, SEL) {
    return constantString(@"iPhone");
}
id deviceLocalizedModel(id, SEL) {
    return constantString(@"iPhone");
}
id deviceName(id, SEL) {
    return constantString(@"Mosaic");
}
int32_t deviceUserInterfaceIdiom(id, SEL) {
    const char* configured = std::getenv("MOSAIC_LEGACY32_UI_IDIOM");
    return configured != nullptr && configured[0] != '\0'
               ? static_cast<int32_t>(std::strtol(configured, nullptr, 10))
               : 0;
}
int32_t deviceOrientation(id, SEL) {
    return 1;
}
BOOL deviceMultitaskingSupported(id, SEL) {
    return YES;
}
id deviceIdentifierForVendor(id, SEL) {
    static NSUUID* identifier =
        [[NSUUID alloc] initWithUUIDString:@"4D4F5341-4943-4032-4249-544445564943"];
    return identifier;
}

id screenMainScreen(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] { gMainScreen = [[receiver alloc] init]; });
    return gMainScreen;
}

id screenScreens(id receiver, SEL command) {
    id main = screenMainScreen(receiver, command);
    return main != nil ? @[ main ] : @[];
}
id screenAvailableModes(id, SEL) {
    return @[];
}
id screenCurrentMode(id, SEL) {
    return nil;
}
float screenBrightness(id, SEL) {
    return 1.0f;
}

CGRect screenBounds(id, SEL) {
    const char* widthText = std::getenv("MOSAIC_LEGACY32_SCREEN_WIDTH");
    const char* heightText = std::getenv("MOSAIC_LEGACY32_SCREEN_HEIGHT");
    const double width = widthText != nullptr ? std::strtod(widthText, nullptr) : 320.0;
    const double height = heightText != nullptr ? std::strtod(heightText, nullptr) : 568.0;
    return CGRectMake(0.0, 0.0, width > 0 ? width : 320.0, height > 0 ? height : 568.0);
}

double screenScale(id, SEL) {
    return 2.0;
}

bool addInstanceMethod(Class cls, const char* selectorName, IMP implementation,
                       const char* encoding) {
    return class_addMethod(cls, sel_registerName(selectorName), implementation, encoding);
}

bool addClassMethod(Class cls, const char* selectorName, IMP implementation, const char* encoding) {
    Class meta = object_getClass(cls);
    return meta != Nil &&
           class_addMethod(meta, sel_registerName(selectorName), implementation, encoding);
}

Class createClass(const char* name, const char* superclass) {
    if (Class existing = objc_getClass(name); existing != Nil)
        return existing;
    Class base = objc_getClass(superclass);
    if (base == Nil)
        return Nil;
    Class cls = objc_allocateClassPair(base, name, 0);
    if (cls != Nil)
        objc_registerClassPair(cls);
    return cls;
}

BOOL responderCanBecomeFirstResponder(id, SEL) {
    return NO;
}
BOOL responderBecomeFirstResponder(id, SEL) {
    return NO;
}
BOOL responderResignFirstResponder(id, SEL) {
    return YES;
}
id responderNextResponder(id, SEL) {
    return nil;
}

void registerUIControlTargetActions() {
    Class control = resolveAppleUIKit32StructuralClass("UIControl");
    if (control == Nil) return;
    const SEL addSelector = sel_registerName("addTarget:action:forControlEvents:");
    const SEL removeSelector = sel_registerName("removeTarget:action:forControlEvents:");
    class_replaceMethod(control, addSelector, reinterpret_cast<IMP>(controlAddTarget), "v@:@:Q");
    class_replaceMethod(control, removeSelector, reinterpret_cast<IMP>(controlRemoveTarget),
                        "v@:@:Q");
}

void registerUITouchAndEvent() {
    Class touch = createClass("UITouch", "NSObject");
    if (touch != Nil) {
        addInstanceMethod(touch, "locationInView:",
                          reinterpret_cast<IMP>(touchLocationInView),
                          "{CGPoint=dd}@:@");
    }
    Class event = createClass("UIEvent", "NSObject");
    if (event != Nil) {
        addInstanceMethod(event, "timestamp", reinterpret_cast<IMP>(eventTimestamp), "d@:");
        addInstanceMethod(event, "touchesForView:",
                          reinterpret_cast<IMP>(eventTouchesForView), "@@:@");
        addInstanceMethod(event, "allTouches",
                          reinterpret_cast<IMP>(eventAllTouches), "@@:");
    }
}

void registerUIResponder() {
    Class cls = createClass("UIResponder", "NSObject");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "canBecomeFirstResponder",
                      reinterpret_cast<IMP>(responderCanBecomeFirstResponder), "B@:");
    addInstanceMethod(cls, "becomeFirstResponder",
                      reinterpret_cast<IMP>(responderBecomeFirstResponder), "B@:");
    addInstanceMethod(cls, "resignFirstResponder",
                      reinterpret_cast<IMP>(responderResignFirstResponder), "B@:");
    addInstanceMethod(cls, "nextResponder", reinterpret_cast<IMP>(responderNextResponder), "@@:");
}

void registerUIView() {
    Class cls = createClass("UIView", "UIResponder");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(viewInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(viewInitWithFrame),
                      "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "frame", reinterpret_cast<IMP>(viewFrame),
                      "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "setFrame:", reinterpret_cast<IMP>(viewSetFrame),
                      "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "bounds", reinterpret_cast<IMP>(viewBounds),
                      "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "center", reinterpret_cast<IMP>(viewCenter), "{CGPoint=dd}@:");
    addInstanceMethod(cls, "setCenter:", reinterpret_cast<IMP>(viewSetCenter), "v@:{CGPoint=dd}");
    addInstanceMethod(cls, "addSubview:", reinterpret_cast<IMP>(viewAddSubview), "v@:@");
    addInstanceMethod(cls, "insertSubview:atIndex:", reinterpret_cast<IMP>(viewInsertSubviewAtIndex),
                      "v@:@I");
    addInstanceMethod(cls, "insertSubview:aboveSubview:", reinterpret_cast<IMP>(viewInsertSubviewAbove),
                      "v@:@@");
    addInstanceMethod(cls, "insertSubview:belowSubview:", reinterpret_cast<IMP>(viewInsertSubviewBelow),
                      "v@:@@");
    addInstanceMethod(cls, "bringSubviewToFront:", reinterpret_cast<IMP>(viewBringSubviewToFront),
                      "v@:@");
    addInstanceMethod(cls, "sendSubviewToBack:", reinterpret_cast<IMP>(viewSendSubviewToBack),
                      "v@:@");
    addInstanceMethod(cls, "exchangeSubviewAtIndex:withSubviewAtIndex:",
                      reinterpret_cast<IMP>(viewExchangeSubviews), "v@:II");
    addInstanceMethod(cls, "superview", reinterpret_cast<IMP>(viewSuperview), "@@:");
    addInstanceMethod(cls, "setHidden:", reinterpret_cast<IMP>(viewSetHidden), "v@:B");
    addInstanceMethod(cls, "isHidden", reinterpret_cast<IMP>(viewIsHidden), "B@:");
    addInstanceMethod(cls, "hidden", reinterpret_cast<IMP>(viewIsHidden), "B@:");
    addInstanceMethod(cls, "setOpaque:", reinterpret_cast<IMP>(viewSetOpaque), "v@:B");
    addInstanceMethod(cls, "isOpaque", reinterpret_cast<IMP>(viewIsOpaque), "B@:");
    addInstanceMethod(cls, "opaque", reinterpret_cast<IMP>(viewIsOpaque), "B@:");
    addInstanceMethod(cls, "setClearsContextBeforeDrawing:",
                      reinterpret_cast<IMP>(viewSetClearsContextBeforeDrawing), "v@:c");
    addInstanceMethod(cls, "clearsContextBeforeDrawing",
                      reinterpret_cast<IMP>(viewClearsContextBeforeDrawing), "c@:");
    addInstanceMethod(cls, "setAlpha:", reinterpret_cast<IMP>(viewSetAlpha), "v@:d");
    addInstanceMethod(cls, "alpha", reinterpret_cast<IMP>(viewAlpha), "d@:");
    addInstanceMethod(cls, "setTag:", reinterpret_cast<IMP>(viewSetTag), "v@:q");
    addInstanceMethod(cls, "tag", reinterpret_cast<IMP>(viewTag), "q@:");
    addInstanceMethod(cls, "setBackgroundColor:", reinterpret_cast<IMP>(viewSetBackgroundColor),
                      "v@:@");
    addInstanceMethod(cls, "backgroundColor", reinterpret_cast<IMP>(viewBackgroundColor), "@@:");
    addInstanceMethod(cls, "setAutoresizingMask:", reinterpret_cast<IMP>(viewSetAutoresizingMask),
                      "v@:I");
    addInstanceMethod(cls, "autoresizingMask", reinterpret_cast<IMP>(viewAutoresizingMask), "I@:");
    addInstanceMethod(cls, "setUserInteractionEnabled:",
                      reinterpret_cast<IMP>(viewSetUserInteractionEnabled), "v@:B");
    addInstanceMethod(cls, "isUserInteractionEnabled",
                      reinterpret_cast<IMP>(viewUserInteractionEnabled), "B@:");
    addInstanceMethod(cls, "setMultipleTouchEnabled:",
                      reinterpret_cast<IMP>(viewSetMultipleTouchEnabled), "v@:c");
    addInstanceMethod(cls, "isMultipleTouchEnabled",
                      reinterpret_cast<IMP>(viewMultipleTouchEnabled), "c@:");
    addInstanceMethod(cls, "setExclusiveTouch:", reinterpret_cast<IMP>(viewSetExclusiveTouch),
                      "v@:c");
    addInstanceMethod(cls, "isExclusiveTouch", reinterpret_cast<IMP>(viewExclusiveTouch), "c@:");
    addInstanceMethod(cls, "setClipsToBounds:", reinterpret_cast<IMP>(viewSetClipsToBounds),
                      "v@:c");
    addInstanceMethod(cls, "clipsToBounds", reinterpret_cast<IMP>(viewClipsToBounds), "c@:");
    addInstanceMethod(cls, "setContentMode:", reinterpret_cast<IMP>(viewSetContentMode), "v@:i");
    addInstanceMethod(cls, "contentMode", reinterpret_cast<IMP>(viewContentMode), "i@:");
    addInstanceMethod(cls, "setAutoresizesSubviews:",
                      reinterpret_cast<IMP>(viewSetAutoresizesSubviews), "v@:c");
    addInstanceMethod(cls, "autoresizesSubviews",
                      reinterpret_cast<IMP>(viewAutoresizesSubviews), "c@:");
    addInstanceMethod(cls, "addGestureRecognizer:", reinterpret_cast<IMP>(viewAddGestureRecognizer),
                      "v@:@");
    addInstanceMethod(cls, "gestureRecognizers", reinterpret_cast<IMP>(viewGestureRecognizers), "@@:");
    addInstanceMethod(cls, "subviews", reinterpret_cast<IMP>(viewSubviews), "@@:");
    addInstanceMethod(cls, "viewWithTag:", reinterpret_cast<IMP>(viewWithTag), "@@:q");
    addInstanceMethod(cls, "removeFromSuperview", reinterpret_cast<IMP>(viewRemoveFromSuperview),
                      "v@:");
    addInstanceMethod(cls, "setNeedsLayout", reinterpret_cast<IMP>(viewInvalidate), "v@:");
    addInstanceMethod(cls, "layoutIfNeeded", reinterpret_cast<IMP>(viewInvalidate), "v@:");
    addInstanceMethod(cls, "setNeedsDisplay", reinterpret_cast<IMP>(viewInvalidate), "v@:");
}

void registerUILabel() {
    Class cls = createClass("UILabel", "UIView");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(labelInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(labelInitWithFrame),
                      "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "setText:", reinterpret_cast<IMP>(labelSetText), "v@:@");
    addInstanceMethod(cls, "text", reinterpret_cast<IMP>(labelText), "@@:");
    addInstanceMethod(cls, "setTextAlignment:", reinterpret_cast<IMP>(labelSetTextAlignment),
                      "v@:i");
    addInstanceMethod(cls, "textAlignment", reinterpret_cast<IMP>(labelTextAlignment), "i@:");
    addInstanceMethod(cls, "setTextColor:", reinterpret_cast<IMP>(labelSetTextColor), "v@:@");
    addInstanceMethod(cls, "textColor", reinterpret_cast<IMP>(labelTextColor), "@@:");
    addInstanceMethod(cls, "setFont:", reinterpret_cast<IMP>(labelSetFont), "v@:@");
    addInstanceMethod(cls, "font", reinterpret_cast<IMP>(labelFont), "@@:");
    addInstanceMethod(cls, "setNumberOfLines:", reinterpret_cast<IMP>(labelSetNumberOfLines),
                      "v@:i");
    addInstanceMethod(cls, "numberOfLines", reinterpret_cast<IMP>(labelNumberOfLines), "i@:");
    addInstanceMethod(cls, "setShadowColor:", reinterpret_cast<IMP>(labelSetShadowColor), "v@:@");
    addInstanceMethod(cls, "shadowColor", reinterpret_cast<IMP>(labelShadowColor), "@@:");
    addInstanceMethod(cls, "setShadowOffset:", reinterpret_cast<IMP>(labelSetShadowOffset),
                      "v@:{CGSize=dd}");
    addInstanceMethod(cls, "shadowOffset", reinterpret_cast<IMP>(labelShadowOffset),
                      "{CGSize=dd}@:");
    addInstanceMethod(cls, "setLineBreakMode:", reinterpret_cast<IMP>(labelSetLineBreakMode),
                      "v@:i");
    addInstanceMethod(cls, "lineBreakMode", reinterpret_cast<IMP>(labelLineBreakMode), "i@:");
    addInstanceMethod(cls, "setAdjustsFontSizeToFitWidth:",
                      reinterpret_cast<IMP>(labelSetAdjustsFontSize), "v@:B");
    addInstanceMethod(cls, "adjustsFontSizeToFitWidth", reinterpret_cast<IMP>(labelAdjustsFontSize),
                      "B@:");
    addInstanceMethod(cls, "sizeToFit", reinterpret_cast<IMP>(labelSizeToFit), "v@:");
}

void registerUIViewController() {
    Class cls = createClass("UIViewController", "UIResponder");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(controllerInit), "@@:");
    addInstanceMethod(cls, "view", reinterpret_cast<IMP>(controllerView), "@@:");
    addInstanceMethod(cls, "setView:", reinterpret_cast<IMP>(controllerSetView), "v@:@");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(controllerSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(controllerTitle), "@@:");
    addInstanceMethod(cls, "setTabBarItem:", reinterpret_cast<IMP>(controllerSetTabBarItem),
                      "v@:@");
    addInstanceMethod(cls, "tabBarItem", reinterpret_cast<IMP>(controllerTabBarItem), "@@:");
    addInstanceMethod(cls, "navigationItem", reinterpret_cast<IMP>(controllerNavigationItem),
                      "@@:");
    addInstanceMethod(cls, "navigationController",
                      reinterpret_cast<IMP>(controllerNavigationController), "@@:");
    addInstanceMethod(cls, "presentViewController:animated:completion:",
                      reinterpret_cast<IMP>(controllerPresent), "v@:@B^v");
    addInstanceMethod(cls, "presentedViewController",
                      reinterpret_cast<IMP>(controllerPresentedViewController), "@@:");
    addInstanceMethod(cls, "presentingViewController",
                      reinterpret_cast<IMP>(controllerPresentingViewController), "@@:");
    addInstanceMethod(cls, "dismissViewControllerAnimated:completion:",
                      reinterpret_cast<IMP>(controllerDismiss), "v@:B^v");
    addInstanceMethod(cls, "interfaceOrientation",
                      reinterpret_cast<IMP>(controllerInterfaceOrientation), "i@:");
    addInstanceMethod(cls, "shouldAutorotate", reinterpret_cast<IMP>(controllerShouldAutorotate),
                      "c@:");
    addInstanceMethod(cls, "shouldAutorotateToInterfaceOrientation:",
                      reinterpret_cast<IMP>(controllerShouldAutorotateToInterfaceOrientation),
                      "c@:i");
    addInstanceMethod(cls, "supportedInterfaceOrientations",
                      reinterpret_cast<IMP>(controllerSupportedInterfaceOrientations), "I@:");
    addInstanceMethod(cls, "preferredInterfaceOrientationForPresentation",
                      reinterpret_cast<IMP>(controllerPreferredInterfaceOrientation), "i@:");
    addInstanceMethod(cls, "didRotateFromInterfaceOrientation:",
                      reinterpret_cast<IMP>(controllerRotationNoop), "v@:i");
    addInstanceMethod(cls, "willRotateToInterfaceOrientation:duration:",
                      reinterpret_cast<IMP>(controllerRotationDurationNoop), "v@:id");
    addInstanceMethod(cls, "willAnimateRotationToInterfaceOrientation:duration:",
                      reinterpret_cast<IMP>(controllerRotationDurationNoop), "v@:id");
    addInstanceMethod(cls, "setNeedsUpdateOfSupportedInterfaceOrientations",
                      reinterpret_cast<IMP>(controllerSetNeedsOrientationUpdate), "v@:");
}

void registerUIAlertCompatibility() {
    Class action = createClass("UIAlertAction", "NSObject");
    if (action != Nil) {
        addClassMethod(action, "actionWithTitle:style:handler:",
                       reinterpret_cast<IMP>(alertActionFactory), "@@:@i^v");
        addInstanceMethod(action, "title", reinterpret_cast<IMP>(alertActionTitle), "@@:");
        addInstanceMethod(action, "style", reinterpret_cast<IMP>(alertActionStyle), "i@:");
        addInstanceMethod(action, "setEnabled:", reinterpret_cast<IMP>(barButtonSetEnabled), "v@:B");
        addInstanceMethod(action, "isEnabled", reinterpret_cast<IMP>(barButtonEnabled), "B@:");
    }

    Class controller = createClass("UIAlertController", "UIViewController");
    if (controller != Nil) {
        addClassMethod(controller, "alertControllerWithTitle:message:preferredStyle:",
                       reinterpret_cast<IMP>(alertControllerFactory), "@@:@@i");
        addInstanceMethod(controller, "addAction:",
                          reinterpret_cast<IMP>(alertControllerAddAction), "v@:@");
        addInstanceMethod(controller, "actions", reinterpret_cast<IMP>(alertControllerActions),
                          "@@:");
        addInstanceMethod(controller, "message", reinterpret_cast<IMP>(alertControllerMessage),
                          "@@:");
        addInstanceMethod(controller, "view", reinterpret_cast<IMP>(alertControllerView), "@@:");
    }
}

void registerUINavigationController() {
    Class cls = createClass("UINavigationController", "UIViewController");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "initWithRootViewController:",
                      reinterpret_cast<IMP>(navigationInitWithRootViewController), "@@:@");
    addInstanceMethod(cls, "view", reinterpret_cast<IMP>(navigationControllerView), "@@:");
    addInstanceMethod(cls, "topViewController", reinterpret_cast<IMP>(navigationTopViewController),
                      "@@:");
    addInstanceMethod(cls, "visibleViewController",
                      reinterpret_cast<IMP>(navigationVisibleViewController), "@@:");
    addInstanceMethod(cls, "viewControllers", reinterpret_cast<IMP>(navigationViewControllers),
                      "@@:");
    addInstanceMethod(
        cls, "setViewControllers:", reinterpret_cast<IMP>(navigationSetViewControllers), "v@:@");
    addInstanceMethod(cls, "pushViewController:animated:",
                      reinterpret_cast<IMP>(navigationPushViewController), "v@:@B");
    addInstanceMethod(cls, "popViewControllerAnimated:",
                      reinterpret_cast<IMP>(navigationPopViewController), "@@:B");
    addInstanceMethod(cls, "navigationBar", reinterpret_cast<IMP>(navigationBar), "@@:");
}

void registerUINavigationBar() {
    Class cls = createClass("UINavigationBar", "UIView");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "setTintColor:", reinterpret_cast<IMP>(barSetTintColor), "v@:@");
    addInstanceMethod(cls, "tintColor", reinterpret_cast<IMP>(barTintColor), "@@:");
    addInstanceMethod(cls, "setBarStyle:", reinterpret_cast<IMP>(barSetStyle), "v@:i");
    addInstanceMethod(cls, "barStyle", reinterpret_cast<IMP>(barStyle), "i@:");
    addInstanceMethod(cls, "setBackgroundImage:forBarMetrics:",
                      reinterpret_cast<IMP>(barSetBackgroundImage), "v@:@i");
    addInstanceMethod(
        cls, "setTitleTextAttributes:", reinterpret_cast<IMP>(barSetTitleTextAttributes), "v@:@");
    addInstanceMethod(cls, "titleTextAttributes", reinterpret_cast<IMP>(barTitleTextAttributes),
                      "@@:");
}

void registerUITabBar() {
    createClass("UITabBar", "UIView");
}

void registerUINavigationItem() {
    Class cls = createClass("UINavigationItem", "NSObject");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(navigationItemInit), "@@:");
    addInstanceMethod(cls, "setLeftBarButtonItem:", reinterpret_cast<IMP>(navigationItemSetLeft),
                      "v@:@");
    addInstanceMethod(cls, "leftBarButtonItem", reinterpret_cast<IMP>(navigationItemLeft), "@@:");
    addInstanceMethod(cls, "setRightBarButtonItem:", reinterpret_cast<IMP>(navigationItemSetRight),
                      "v@:@");
    addInstanceMethod(cls, "rightBarButtonItem", reinterpret_cast<IMP>(navigationItemRight), "@@:");
    addInstanceMethod(
        cls, "setLeftBarButtonItems:", reinterpret_cast<IMP>(navigationItemSetLeftItems), "v@:@");
    addInstanceMethod(cls, "leftBarButtonItems", reinterpret_cast<IMP>(navigationItemLeftItems),
                      "@@:");
    addInstanceMethod(
        cls, "setRightBarButtonItems:", reinterpret_cast<IMP>(navigationItemSetRightItems), "v@:@");
    addInstanceMethod(cls, "rightBarButtonItems", reinterpret_cast<IMP>(navigationItemRightItems),
                      "@@:");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(navigationItemSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(navigationItemTitle), "@@:");
}

void registerUIBarButtonItem() {
    Class cls = createClass("UIBarButtonItem", "NSObject");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "initWithTitle:style:target:action:",
                      reinterpret_cast<IMP>(barButtonInitTitle), "@@:@i@:");
    addInstanceMethod(cls, "initWithBarButtonSystemItem:target:action:",
                      reinterpret_cast<IMP>(barButtonInitSystem), "@@:i@:");
    addInstanceMethod(cls, "initWithImage:style:target:action:",
                      reinterpret_cast<IMP>(barButtonInitImage), "@@:@i@:");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(barButtonSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(barButtonTitle), "@@:");
    addInstanceMethod(cls, "setEnabled:", reinterpret_cast<IMP>(barButtonSetEnabled), "v@:B");
    addInstanceMethod(cls, "isEnabled", reinterpret_cast<IMP>(barButtonEnabled), "B@:");
}

void registerUIScrollView() {
    Class cls = createClass("UIScrollView", "UIView");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(scrollInitWithFrame),
                      "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "setAlwaysBounceVertical:",
                      reinterpret_cast<IMP>(scrollSetAlwaysBounceVertical), "v@:B");
    addInstanceMethod(cls, "alwaysBounceVertical",
                      reinterpret_cast<IMP>(scrollAlwaysBounceVertical), "B@:");
    addInstanceMethod(cls, "setAlwaysBounceHorizontal:",
                      reinterpret_cast<IMP>(scrollSetAlwaysBounceHorizontal), "v@:B");
    addInstanceMethod(cls, "alwaysBounceHorizontal",
                      reinterpret_cast<IMP>(scrollAlwaysBounceHorizontal), "B@:");
    addInstanceMethod(cls, "setContentInset:", reinterpret_cast<IMP>(scrollSetContentInset),
                      "v@:{UIEdgeInsets=dddd}");
    addInstanceMethod(cls, "contentInset", reinterpret_cast<IMP>(scrollContentInset),
                      "{UIEdgeInsets=dddd}@:");
    addInstanceMethod(cls,
                      "setScrollIndicatorInsets:", reinterpret_cast<IMP>(scrollSetIndicatorInsets),
                      "v@:{UIEdgeInsets=dddd}");
    addInstanceMethod(cls, "scrollIndicatorInsets", reinterpret_cast<IMP>(scrollIndicatorInsets),
                      "{UIEdgeInsets=dddd}@:");
    addInstanceMethod(cls, "setContentOffset:", reinterpret_cast<IMP>(scrollSetContentOffset),
                      "v@:{CGPoint=dd}");
    addInstanceMethod(cls, "setContentOffset:animated:",
                      reinterpret_cast<IMP>(scrollSetContentOffsetAnimated), "v@:{CGPoint=dd}B");
    addInstanceMethod(cls, "contentOffset", reinterpret_cast<IMP>(scrollContentOffset),
                      "{CGPoint=dd}@:");
    addInstanceMethod(cls, "setContentSize:", reinterpret_cast<IMP>(scrollSetContentSize),
                      "v@:{CGSize=dd}");
    addInstanceMethod(cls, "contentSize", reinterpret_cast<IMP>(scrollContentSize),
                      "{CGSize=dd}@:");
    addInstanceMethod(cls, "setScrollEnabled:", reinterpret_cast<IMP>(scrollSetEnabled), "v@:B");
    addInstanceMethod(cls, "isScrollEnabled", reinterpret_cast<IMP>(scrollEnabled), "B@:");
    addInstanceMethod(cls, "setShowsHorizontalScrollIndicator:",
                      reinterpret_cast<IMP>(scrollSetShowsHorizontal), "v@:B");
    addInstanceMethod(cls, "showsHorizontalScrollIndicator",
                      reinterpret_cast<IMP>(scrollShowsHorizontal), "B@:");
    addInstanceMethod(cls, "setShowsVerticalScrollIndicator:",
                      reinterpret_cast<IMP>(scrollSetShowsVertical), "v@:B");
    addInstanceMethod(cls, "showsVerticalScrollIndicator",
                      reinterpret_cast<IMP>(scrollShowsVertical), "B@:");
    addInstanceMethod(cls,
                      "scrollRectToVisible:animated:", reinterpret_cast<IMP>(scrollRectToVisible),
                      "v@:{CGRect={CGPoint=dd}{CGSize=dd}}B");
}

void registerGestureRecognizers() {
    Class base = createClass("UIGestureRecognizer", "NSObject");
    if (base != Nil) {
        addInstanceMethod(base, "initWithTarget:action:", reinterpret_cast<IMP>(gestureInitTarget),
                          "@@:@:");
        addInstanceMethod(base, "setDelegate:", reinterpret_cast<IMP>(gestureSetDelegate), "v@:@");
        addInstanceMethod(base, "delegate", reinterpret_cast<IMP>(gestureDelegate), "@@:");
        addInstanceMethod(base, "view", reinterpret_cast<IMP>(gestureView), "@@:");
        addInstanceMethod(base, "state", reinterpret_cast<IMP>(gestureState), "i@:");
        addInstanceMethod(base, "setEnabled:", reinterpret_cast<IMP>(gestureSetEnabled), "v@:B");
        addInstanceMethod(base, "isEnabled", reinterpret_cast<IMP>(gestureEnabled), "B@:");
    }
    Class swipe = createClass("UISwipeGestureRecognizer", "UIGestureRecognizer");
    if (swipe != Nil) {
        addInstanceMethod(swipe, "setDirection:", reinterpret_cast<IMP>(gestureSetDirection), "v@:I");
        addInstanceMethod(swipe, "direction", reinterpret_cast<IMP>(gestureDirection), "I@:");
        addInstanceMethod(swipe, "setNumberOfTouchesRequired:",
                          reinterpret_cast<IMP>(gestureSetTouchesRequired), "v@:I");
        addInstanceMethod(swipe, "numberOfTouchesRequired",
                          reinterpret_cast<IMP>(gestureTouchesRequired), "I@:");
    }
    Class tap = createClass("UITapGestureRecognizer", "UIGestureRecognizer");
    if (tap != Nil) {
        addInstanceMethod(tap, "setNumberOfTapsRequired:",
                          reinterpret_cast<IMP>(gestureSetTapsRequired), "v@:I");
        addInstanceMethod(tap, "numberOfTapsRequired",
                          reinterpret_cast<IMP>(gestureTapsRequired), "I@:");
        addInstanceMethod(tap, "setNumberOfTouchesRequired:",
                          reinterpret_cast<IMP>(gestureSetTouchesRequired), "v@:I");
        addInstanceMethod(tap, "numberOfTouchesRequired",
                          reinterpret_cast<IMP>(gestureTouchesRequired), "I@:");
    }
    Class longPress = createClass("UILongPressGestureRecognizer", "UIGestureRecognizer");
    if (longPress != Nil)
        addInstanceMethod(longPress,
                          "setMinimumPressDuration:", reinterpret_cast<IMP>(longPressSetDuration),
                          "v@:d");
}

void registerUIActivityIndicatorView() {
    Class cls = createClass("UIActivityIndicatorView", "UIView");
    if (cls == Nil)
        return;
    addInstanceMethod(
        cls, "initWithActivityIndicatorStyle:", reinterpret_cast<IMP>(activityInitStyle), "@@:i");
    addInstanceMethod(cls, "setHidesWhenStopped:", reinterpret_cast<IMP>(activitySetHides), "v@:B");
    addInstanceMethod(cls, "startAnimating", reinterpret_cast<IMP>(activityStart), "v@:");
    addInstanceMethod(cls, "stopAnimating", reinterpret_cast<IMP>(activityStop), "v@:");
    addInstanceMethod(cls, "isAnimating", reinterpret_cast<IMP>(activityAnimating), "B@:");
}

void registerUIFont() {
    // AppKit loads UIFoundation, which already owns a private macOS UIFont.
    // Never graft Legacy32 UIKit methods onto that host class.
    Class cls = createClass("MosaicLegacy32UIFont", "NSObject");
    if (cls == Nil)
        return;
    addClassMethod(cls, "systemFontOfSize:", reinterpret_cast<IMP>(fontSystemSize), "@@:d");
    addClassMethod(cls, "boldSystemFontOfSize:", reinterpret_cast<IMP>(fontSystemSize), "@@:d");
}

void registerUITabBarItem() {
    Class cls = createClass("UITabBarItem", "NSObject");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "initWithTitle:image:tag:", reinterpret_cast<IMP>(tabBarItemInit),
                      "@@:@@i");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(tabBarItemSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(tabBarItemTitle), "@@:");
    addInstanceMethod(cls, "setImage:", reinterpret_cast<IMP>(tabBarItemSetImage), "v@:@");
    addInstanceMethod(cls, "image", reinterpret_cast<IMP>(tabBarItemImage), "@@:");
    addInstanceMethod(cls, "setBadgeValue:", reinterpret_cast<IMP>(tabBarItemSetBadgeValue),
                      "v@:@");
    addInstanceMethod(cls, "badgeValue", reinterpret_cast<IMP>(tabBarItemBadgeValue), "@@:");
    addInstanceMethod(cls, "tag", reinterpret_cast<IMP>(tabBarItemTag), "i@:");
}

void registerUITabBarController() {
    Class cls = createClass("UITabBarController", "UIViewController");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "view", reinterpret_cast<IMP>(tabControllerView), "@@:");
    addInstanceMethod(cls, "tabBar", reinterpret_cast<IMP>(tabControllerTabBar), "@@:");
    addInstanceMethod(
        cls, "setViewControllers:", reinterpret_cast<IMP>(tabControllerSetViewControllers), "v@:@");
    addInstanceMethod(cls, "viewControllers", reinterpret_cast<IMP>(tabControllerViewControllers),
                      "@@:");
    addInstanceMethod(
        cls, "setSelectedIndex:", reinterpret_cast<IMP>(tabControllerSetSelectedIndex), "v@:I");
    addInstanceMethod(cls, "selectedIndex", reinterpret_cast<IMP>(tabControllerSelectedIndex),
                      "I@:");
}

void registerUIImage() {
    Class cls = createClass("UIImage", "NSObject");
    if (cls == Nil)
        return;
    addClassMethod(cls, "imageNamed:", reinterpret_cast<IMP>(imageWithContentsOfFile), "@@:@");
    addClassMethod(cls, "imageWithContentsOfFile:", reinterpret_cast<IMP>(imageWithContentsOfFile),
                   "@@:@");
    addClassMethod(cls, "imageWithData:", reinterpret_cast<IMP>(imageWithData), "@@:@");
    addClassMethod(cls, "imageWithData:scale:", reinterpret_cast<IMP>(imageWithDataScale),
                   "@@:@d");
    addClassMethod(cls, "imageWithCGImage:", reinterpret_cast<IMP>(imageWithCGImage), "@@:^v");
    addClassMethod(cls, "imageWithCGImage:scale:orientation:",
                   reinterpret_cast<IMP>(imageWithCGImageScaleOrientation), "@@:^vdi");
    addInstanceMethod(cls, "initWithContentsOfFile:", reinterpret_cast<IMP>(imageInitContentsOfFile),
                      "@@:@");
    addInstanceMethod(cls, "initWithData:", reinterpret_cast<IMP>(imageInitData), "@@:@");
    addInstanceMethod(cls, "initWithData:scale:", reinterpret_cast<IMP>(imageInitDataScale),
                      "@@:@d");
    addInstanceMethod(cls, "scale", reinterpret_cast<IMP>(imageScale), "d@:");
    addInstanceMethod(cls, "size", reinterpret_cast<IMP>(imageSize), "{CGSize=dd}@:");
    addInstanceMethod(cls, "CGImage", reinterpret_cast<IMP>(imageCGImage), "^v@:");
    addInstanceMethod(cls, "stretchableImageWithLeftCapWidth:topCapHeight:",
                      reinterpret_cast<IMP>(imageStretchable), "@@:ii");
    addInstanceMethod(cls, "drawInRect:", reinterpret_cast<IMP>(imageDrawInRect),
                      "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
}

void registerUIBezierPath() {
    Class cls = createClass("UIBezierPath", "NSObject");
    if (cls == Nil)
        return;
    addClassMethod(cls, "bezierPath", reinterpret_cast<IMP>(objectFactory), "@@:");
    addClassMethod(cls, "bezierPathWithRect:", reinterpret_cast<IMP>(objectFactoryRect),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addClassMethod(cls, "bezierPathWithOvalInRect:", reinterpret_cast<IMP>(objectFactoryRect),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addClassMethod(cls, "bezierPathWithRoundedRect:cornerRadius:",
                   reinterpret_cast<IMP>(objectFactoryRoundedRect),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}d");
    addInstanceMethod(cls, "moveToPoint:", reinterpret_cast<IMP>(pathPoint), "v@:{CGPoint=dd}");
    addInstanceMethod(cls, "addLineToPoint:", reinterpret_cast<IMP>(pathPoint), "v@:{CGPoint=dd}");
    addInstanceMethod(cls, "closePath", reinterpret_cast<IMP>(pathVoid), "v@:");
    addInstanceMethod(cls, "fill", reinterpret_cast<IMP>(pathVoid), "v@:");
    addInstanceMethod(cls, "stroke", reinterpret_cast<IMP>(pathVoid), "v@:");
    addInstanceMethod(cls, "setLineWidth:", reinterpret_cast<IMP>(pathSetDouble), "v@:d");
    addInstanceMethod(cls, "setLineCapStyle:", reinterpret_cast<IMP>(pathSetInteger), "v@:i");
    addInstanceMethod(cls, "setLineJoinStyle:", reinterpret_cast<IMP>(pathSetInteger), "v@:i");
}

void registerUIWindow() {
    Class cls = createClass("UIWindow", "UIView");
    if (cls == Nil)
        return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(windowInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(windowInitWithFrame),
                      "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(
        cls, "setRootViewController:", reinterpret_cast<IMP>(windowSetRootViewController), "v@:@");
    addInstanceMethod(cls, "rootViewController", reinterpret_cast<IMP>(windowRootViewController),
                      "@@:");
    addInstanceMethod(cls, "makeKeyAndVisible", reinterpret_cast<IMP>(windowMakeKeyAndVisible),
                      "v@:");
    addInstanceMethod(cls, "isKeyWindow", reinterpret_cast<IMP>(windowIsKeyWindow), "B@:");
}

void registerUIApplication() {
    Class cls = createClass("UIApplication", "UIResponder");
    if (cls == Nil)
        return;
    addClassMethod(cls, "sharedApplication", reinterpret_cast<IMP>(applicationSharedApplication),
                   "@@:");
    addInstanceMethod(cls, "keyWindow", reinterpret_cast<IMP>(applicationKeyWindow), "@@:");
    addInstanceMethod(cls, "windows", reinterpret_cast<IMP>(applicationWindows), "@@:");
    addInstanceMethod(cls, "setDelegate:", reinterpret_cast<IMP>(applicationSetDelegate), "v@:@");
    addInstanceMethod(cls, "delegate", reinterpret_cast<IMP>(applicationDelegate), "@@:");
    addInstanceMethod(cls, "setStatusBarHidden:withAnimation:",
                      reinterpret_cast<IMP>(applicationSetStatusBarHidden), "v@:ci");
    addInstanceMethod(cls, "isStatusBarHidden", reinterpret_cast<IMP>(applicationStatusBarHidden),
                      "c@:");
    addInstanceMethod(cls, "setStatusBarOrientation:",
                      reinterpret_cast<IMP>(applicationSetStatusBarOrientation), "v@:i");
    addInstanceMethod(cls, "statusBarOrientation",
                      reinterpret_cast<IMP>(applicationStatusBarOrientation), "i@:");
    addInstanceMethod(cls, "setIdleTimerDisabled:",
                      reinterpret_cast<IMP>(applicationSetIdleTimerDisabled), "v@:c");
    addInstanceMethod(cls, "isIdleTimerDisabled",
                      reinterpret_cast<IMP>(applicationIdleTimerDisabled), "c@:");
    addInstanceMethod(cls, "openURL:", reinterpret_cast<IMP>(applicationOpenURL), "c@:@");
}

void registerUIColor() {
    Class cls = createClass("UIColor", "NSObject");
    if (cls == Nil)
        return;
    static const char* const singletonSelectors[] = {
        "blackColor",     "darkGrayColor", "lightGrayColor", "whiteColor",
        "grayColor",      "redColor",      "greenColor",     "blueColor",
        "cyanColor",      "yellowColor",   "magentaColor",   "orangeColor",
        "purpleColor",    "brownColor",    "clearColor",     "groupTableViewBackgroundColor",
        "lightTextColor", "darkTextColor"};
    for (const char* selector : singletonSelectors) {
        addClassMethod(cls, selector, reinterpret_cast<IMP>(colorSingleton), "@@:");
    }
    addClassMethod(cls, "colorWithRed:green:blue:alpha:", reinterpret_cast<IMP>(colorWithRGBA),
                   "@@:ffff");
    addClassMethod(cls, "colorWithWhite:alpha:", reinterpret_cast<IMP>(colorWithWhite), "@@:ff");
    addClassMethod(cls, "colorWithPatternImage:", reinterpret_cast<IMP>(colorWithPatternImage),
                   "@@:@");
    addInstanceMethod(cls, "CGColor", reinterpret_cast<IMP>(colorCGColor), "^v@:");
    addInstanceMethod(cls, "colorWithAlphaComponent:",
                      reinterpret_cast<IMP>(colorWithAlphaComponent), "@@:f");
    addInstanceMethod(cls, "set", reinterpret_cast<IMP>(colorSetFill), "v@:");
    addInstanceMethod(cls, "setFill", reinterpret_cast<IMP>(colorSetFill), "v@:");
    addInstanceMethod(cls, "setStroke", reinterpret_cast<IMP>(colorSetStroke), "v@:");
}

void registerUIDevice() {
    Class cls = createClass("UIDevice", "NSObject");
    if (cls == Nil)
        return;
    addClassMethod(cls, "currentDevice", reinterpret_cast<IMP>(deviceCurrentDevice), "@@:");
    addInstanceMethod(cls, "systemName", reinterpret_cast<IMP>(deviceSystemName), "@@:");
    addInstanceMethod(cls, "systemVersion", reinterpret_cast<IMP>(deviceSystemVersion), "@@:");
    addInstanceMethod(cls, "model", reinterpret_cast<IMP>(deviceModel), "@@:");
    addInstanceMethod(cls, "localizedModel", reinterpret_cast<IMP>(deviceLocalizedModel), "@@:");
    addInstanceMethod(cls, "name", reinterpret_cast<IMP>(deviceName), "@@:");
    addInstanceMethod(cls, "userInterfaceIdiom", reinterpret_cast<IMP>(deviceUserInterfaceIdiom),
                      "i@:");
    addInstanceMethod(cls, "orientation", reinterpret_cast<IMP>(deviceOrientation), "i@:");
    addInstanceMethod(cls, "isMultitaskingSupported",
                      reinterpret_cast<IMP>(deviceMultitaskingSupported), "B@:");
    addInstanceMethod(cls, "identifierForVendor", reinterpret_cast<IMP>(deviceIdentifierForVendor),
                      "@@:");
}

void registerUIScreen() {
    Class cls = createClass("UIScreen", "NSObject");
    if (cls == Nil)
        return;
    addClassMethod(cls, "mainScreen", reinterpret_cast<IMP>(screenMainScreen), "@@:");
    addClassMethod(cls, "screens", reinterpret_cast<IMP>(screenScreens), "@@:");
    addInstanceMethod(cls, "bounds", reinterpret_cast<IMP>(screenBounds),
                      "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "applicationFrame", reinterpret_cast<IMP>(screenBounds),
                      "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "nativeBounds", reinterpret_cast<IMP>(screenBounds),
                      "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "availableModes", reinterpret_cast<IMP>(screenAvailableModes), "@@:");
    addInstanceMethod(cls, "currentMode", reinterpret_cast<IMP>(screenCurrentMode), "@@:");
    addInstanceMethod(cls, "brightness", reinterpret_cast<IMP>(screenBrightness), "f@:");
    addInstanceMethod(cls, "scale", reinterpret_cast<IMP>(screenScale), "d@:");
    addInstanceMethod(cls, "nativeScale", reinterpret_cast<IMP>(screenScale), "d@:");
}

void initializeUIKitCompat() {
    registerUITouchAndEvent();
    registerUIResponder();
    registerUIView();
    registerUILabel();
    registerUIViewController();
    registerUIAlertCompatibility();
    registerUINavigationController();
    registerUINavigationBar();
    registerUINavigationItem();
    registerUIBarButtonItem();
    registerUIScrollView();
    registerGestureRecognizers();
    registerUIActivityIndicatorView();
    registerUIFont();
    registerUITabBar();
    registerUITabBarItem();
    registerUITabBarController();
    registerUIImage();
    registerUIBezierPath();
    registerUIWindow();
    registerUIApplication();
    registerUIColor();
    registerUIDevice();
    registerUIScreen();
    registerAppleUIKit32StructuralCompat();
    registerUIControlTargetActions();
    MosaicUIKitPresenterSetPointerEventCallback(enqueuePresenterPointerEvent, nullptr);
}

void ensureUIKitCompat() {
    std::call_once(gUIKitCompatOnce, initializeUIKitCompat);
}

#endif // TARGET_OS_OSX

} // namespace

Class resolveAppleUIKit32CompatClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
    if (className == "UIFont")
        return objc_getClass("MosaicLegacy32UIFont");
    if (Class structural = resolveAppleUIKit32StructuralClass(className); structural != Nil)
        return structural;
#endif
    const std::string name(className);
    return objc_getClass(name.c_str());
}

Class resolveAppleUIKit32CompatMetaClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
    if (className == "UIFont")
        return objc_getMetaClass("MosaicLegacy32UIFont");
    if (Class structural = resolveAppleUIKit32StructuralMetaClass(className); structural != Nil)
        return structural;
#endif
    const std::string name(className);
    return objc_getMetaClass(name.c_str());
}

uint64_t appleUIKit32CompatPresenterHandle(uintptr_t hostObject) {
#if TARGET_OS_OSX
    if (hostObject == 0U) return 0U;
    id object = (__bridge id)reinterpret_cast<void*>(hostObject);
    return presenterHandle(object);
#else
    (void)hostObject;
    return 0U;
#endif
}

void bindAppleUIKit32CompatGuestObject(uintptr_t hostObject, uint32_t guestObject) {
#if TARGET_OS_OSX
    if (hostObject == 0 || guestObject == 0)
        return;
    id object = (__bridge id) reinterpret_cast<void*>(hostObject);
    objc_setAssociatedObject(object, &gGuestObjectKey, @(guestObject),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
#else
    (void)hostObject;
    (void)guestObject;
#endif
}

bool installAppleUIKit32CompatGuestCallback(uintptr_t hostObject, std::string_view selector,
                                             size_t objectArgumentCount) {
#if TARGET_OS_OSX
    if (hostObject == 0 || selector.empty() || objectArgumentCount > 2U)
        return false;
    id object = (__bridge id) reinterpret_cast<void*>(hostObject);
    Class cls = object_getClass(object);
    if (cls == Nil)
        return false;
    const std::string selectorStorage(selector);
    SEL command = sel_registerName(selectorStorage.c_str());
    const char* encoding = objectArgumentCount == 0U ? "v@:"
                           : objectArgumentCount == 1U ? "v@:@" : "v@:@@";
    if (Method existing = class_getInstanceMethod(cls, command); existing != nullptr) {
        const char* existingEncoding = method_getTypeEncoding(existing);
        return existingEncoding != nullptr && std::strcmp(existingEncoding, encoding) == 0;
    }
    IMP implementation = objectArgumentCount == 0U
                             ? reinterpret_cast<IMP>(guestCallbackNoArguments)
                         : objectArgumentCount == 1U
                             ? reinterpret_cast<IMP>(guestCallbackObjectArgument)
                             : reinterpret_cast<IMP>(guestCallbackTwoObjectArguments);
    return class_addMethod(cls, command, implementation, encoding);
#else
    (void)hostObject;
    (void)selector;
    (void)objectArgumentCount;
    return false;
#endif
}

void applyAppleUIKit32CompatImageToView(uintptr_t hostView, uintptr_t hostImage) {
#if TARGET_OS_OSX
    id view = (__bridge id)reinterpret_cast<void*>(hostView);
    id image = (__bridge id)reinterpret_cast<void*>(hostImage);
    if (view == nil || image == nil) return;
    const MosaicUIKitHandle handle = presenterHandle(view);
    NSImage* native = imageHostImage(image);
    if (handle == 0 || native == nil) return;
    NSData* encoded = [native TIFFRepresentation];
    if (encoded.length != 0)
        MosaicUIKitPresenterSetViewImageData(handle, encoded.bytes, encoded.length);
#else
    (void)hostView; (void)hostImage;
#endif
}

bool presentAppleUIKit32CompatBitmap(uintptr_t hostView, std::span<const uint8_t> bytes,
                                      uint32_t width, uint32_t height, uint32_t bytesPerRow,
                                      uint32_t pixelFormat) {
#if TARGET_OS_OSX
    id view = (__bridge id)reinterpret_cast<void*>(hostView);
    if (view == nil || bytes.empty()) return false;
    const MosaicUIKitHandle handle = presenterHandle(view);
    if (handle == 0) return false;
    MosaicUIKitPixelFormat format = MOSAIC_UIKIT_PIXEL_FORMAT_INVALID;
    if (pixelFormat == static_cast<uint32_t>(ObjC32HostPixelFormat::XRGB1555LE))
        format = MOSAIC_UIKIT_PIXEL_FORMAT_XRGB1555_LE;
    else if (pixelFormat == static_cast<uint32_t>(ObjC32HostPixelFormat::RGBA8888))
        format = MOSAIC_UIKIT_PIXEL_FORMAT_RGBA8888;
    if (format == MOSAIC_UIKIT_PIXEL_FORMAT_INVALID) return false;
    MosaicUIKitPresenterSetViewBitmap(handle, bytes.data(), bytes.size(), width, height, bytesPerRow,
                                      format);
    return true;
#else
    (void)hostView; (void)bytes; (void)width; (void)height; (void)bytesPerRow; (void)pixelFormat;
    return false;
#endif
}

bool consumeAppleUIKit32CompatLifecycleRequest(AppleUIKit32LifecycleRequest& request) {
    request = {};
#if TARGET_OS_OSX
    std::scoped_lock lock(gLifecycleRequestMutex);
    if (gLifecycleRequests.empty())
        return false;
    request = std::move(gLifecycleRequests.front());
    gLifecycleRequests.pop_front();
    return true;
#else
    return false;
#endif
}

bool consumeAppleUIKit32CompatBlockRequest(AppleUIKit32BlockRequest& request) {
    request = {};
#if TARGET_OS_OSX
    std::scoped_lock lock(gBlockRequestMutex);
    if (gBlockRequests.empty())
        return false;
    request = gBlockRequests.front();
    gBlockRequests.pop_front();
    return true;
#else
    return false;
#endif
}

void releaseAppleUIKit32CompatLifecycleArgument(uintptr_t hostArgument) {
#if TARGET_OS_OSX
    if (hostArgument != 0U)
        CFRelease(reinterpret_cast<CFTypeRef>(hostArgument));
#else
    (void)hostArgument;
#endif
}

void enqueueAppleUIKit32CompatTableReload(uintptr_t tableHostObject,
                                          uintptr_t dataSourceHostObject) {
#if TARGET_OS_OSX
    id table = (__bridge id) reinterpret_cast<void*>(tableHostObject);
    id dataSource = (__bridge id) reinterpret_cast<void*>(dataSourceHostObject);
    const uint32_t tableGuest = guestObjectForHost(table);
    const uint32_t dataSourceGuest = guestObjectForHost(dataSource);
    if (std::getenv("MOSAIC_LEGACY32_TRACE") != nullptr) {
        std::fprintf(stderr,
                     "[legacy32-uikit] UITableView reload table=%08x dataSource=%08x hostTable=%p "
                     "hostDataSource=%p\n",
                     tableGuest, dataSourceGuest, (__bridge void*)table,
                     (__bridge void*)dataSource);
    }
    if (tableGuest == 0 || dataSourceGuest == 0)
        return;
    std::scoped_lock lock(gTableReloadRequestMutex);
    gTableReloadRequests.push_back({tableGuest, dataSourceGuest});
#else
    (void)tableHostObject;
    (void)dataSourceHostObject;
#endif
}

bool consumeAppleUIKit32CompatTableReloadRequest(AppleUIKit32TableReloadRequest& request) {
    request = {};
#if TARGET_OS_OSX
    std::scoped_lock lock(gTableReloadRequestMutex);
    if (gTableReloadRequests.empty())
        return false;
    request = gTableReloadRequests.front();
    gTableReloadRequests.pop_front();
    return true;
#else
    return false;
#endif
}

} // namespace mosaic::legacy32::detail

#endif
