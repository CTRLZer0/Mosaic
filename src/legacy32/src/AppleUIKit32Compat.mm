#if defined(__APPLE__)

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <TargetConditionals.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include "AppleUIKit32Compat.h"
#include <mosaic/appkit/UIKitPresenter.h>

#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>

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
char gHiddenKey;
char gAlphaKey;
char gBackgroundColorKey;
char gTextKey;
char gViewControllerViewKey;
char gRootViewControllerKey;
char gTitleKey;
char gBadgeValueKey;
char gApplicationDelegateKey;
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
char gTargetKey;
char gActionKey;
char gStyleKey;
char gAutoresizingMaskKey;
char gAlwaysBounceVerticalKey;
char gUserInteractionEnabledKey;
char gTextAlignmentKey;
char gTextColorKey;
char gFontKey;
char gNumberOfLinesKey;
char gAnimatingKey;
char gHidesWhenStoppedKey;
char gDelegateKey;
char gMinimumPressDurationKey;

std::mutex gLifecycleRequestMutex;
std::deque<AppleUIKit32LifecycleRequest> gLifecycleRequests;

uint32_t guestObjectForHost(id object) {
    NSNumber* value = objc_getAssociatedObject(object, &gGuestObjectKey);
    return value != nil ? value.unsignedIntValue : 0;
}

void enqueueGuestLifecycle(id object, std::string_view selector) {
    const uint32_t guestObject = guestObjectForHost(object);
    if (guestObject == 0 || selector.empty()) return;
    std::scoped_lock lock(gLifecycleRequestMutex);
    gLifecycleRequests.push_back({guestObject, std::string(selector)});
}

id constantString(NSString* value) { return value; }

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

void setPresenterHandle(id object, MosaicUIKitHandle handle) {
    objc_setAssociatedObject(object, &gPresenterHandleKey, @(handle), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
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

void viewAddSubview(id self, SEL, id child) {
    if (child == nil) return;
    MosaicUIKitHandle parent = ensureViewHandle(self, CGRectMake(0.0, 0.0, 0.0, 0.0));
    MosaicUIKitHandle childHandle = ensureViewHandle(child, CGRectMake(0.0, 0.0, 0.0, 0.0));
    MosaicUIKitPresenterAddSubview(parent, childHandle);
    objc_setAssociatedObject(child, &gSuperviewKey, self, OBJC_ASSOCIATION_ASSIGN);
}

id viewSuperview(id self, SEL) { return objc_getAssociatedObject(self, &gSuperviewKey); }

void viewSetHidden(id self, SEL, BOOL hidden) {
    objc_setAssociatedObject(self, &gHiddenKey, @(hidden), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (MosaicUIKitPresenterObjectKind(presenterHandle(self)) == MOSAIC_UIKIT_OBJECT_WINDOW) {
        if (hidden) MosaicUIKitPresenterHide(presenterHandle(self));
        else MosaicUIKitPresenterPresent(presenterHandle(self));
    }
}

BOOL viewIsHidden(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gHiddenKey);
    return value != nil ? value.boolValue : NO;
}

void viewSetAlpha(id self, SEL, double alpha) {
    objc_setAssociatedObject(self, &gAlphaKey, @(alpha), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

double viewAlpha(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAlphaKey);
    return value != nil ? value.doubleValue : 1.0;
}

void viewSetBackgroundColor(id self, SEL, id color) {
    objc_setAssociatedObject(self, &gBackgroundColorKey, color, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id viewBackgroundColor(id self, SEL) { return objc_getAssociatedObject(self, &gBackgroundColorKey); }

void viewSetAutoresizingMask(id self, SEL, uint32_t mask) {
    objc_setAssociatedObject(self, &gAutoresizingMaskKey, @(mask), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
uint32_t viewAutoresizingMask(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAutoresizingMaskKey);
    return value != nil ? value.unsignedIntegerValue : 0;
}
void viewSetUserInteractionEnabled(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gUserInteractionEnabledKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL viewUserInteractionEnabled(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gUserInteractionEnabledKey);
    return value == nil ? YES : value.boolValue;
}
void viewAddGestureRecognizer(id, SEL, id) {}
NSArray* viewSubviews(id, SEL) { return @[]; }
void viewRemoveFromSuperview(id self, SEL) {
    objc_setAssociatedObject(self, &gSuperviewKey, nil, OBJC_ASSOCIATION_ASSIGN);
}

id labelInit(id self, SEL) {
    if (presenterHandle(self) == 0) setPresenterHandle(self, MosaicUIKitPresenterCreateLabel({}, ""));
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

id labelText(id self, SEL) { return objc_getAssociatedObject(self, &gTextKey); }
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
}
id labelTextColor(id self, SEL) { return objc_getAssociatedObject(self, &gTextColorKey); }
void labelSetFont(id self, SEL, id value) {
    objc_setAssociatedObject(self, &gFontKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id labelFont(id self, SEL) { return objc_getAssociatedObject(self, &gFontKey); }
void labelSetNumberOfLines(id self, SEL, int32_t value) {
    objc_setAssociatedObject(self, &gNumberOfLinesKey, @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
int32_t labelNumberOfLines(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gNumberOfLinesKey);
    return value != nil ? value.integerValue : 1;
}
void labelSizeToFit(id, SEL) {}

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
    objc_setAssociatedObject(self, &gRootViewControllerKey, controller, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (controller == nil) return;
    id view = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(controller, sel_registerName("view"));
    if (view != nil) viewAddSubview(self, nullptr, view);
}

id windowRootViewController(id self, SEL) {
    return objc_getAssociatedObject(self, &gRootViewControllerKey);
}

void windowMakeKeyAndVisible(id self, SEL) {
    gKeyWindow = self;
    MosaicUIKitPresenterPresent(presenterHandle(self));
    objc_setAssociatedObject(self, &gHiddenKey, @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

BOOL windowIsKeyWindow(id self, SEL) { return self == gKeyWindow; }

id controllerInit(id self, SEL) { return self; }

id controllerView(id self, SEL) {
    id view = objc_getAssociatedObject(self, &gViewControllerViewKey);
    if (view != nil) return view;
    Class viewClass = objc_getClass("UIView");
    if (viewClass == Nil) return nil;
    id allocated = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)viewClass, sel_registerName("alloc"));
    const CGRect frame = CGRectMake(0.0, 0.0, 320.0, 568.0);
    view = reinterpret_cast<id (*)(id, SEL, CGRect)>(objc_msgSend)(
        allocated, sel_registerName("initWithFrame:"), frame);
    objc_setAssociatedObject(self, &gViewControllerViewKey, view, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    // UIKit invokes viewDidLoad exactly once when a controller's view is first
    // materialized. Queue the guest callback; Legacy32 re-enters ARM32 only
    // after the current native Objective-C invocation has unwound.
    enqueueGuestLifecycle(self, "viewDidLoad");
    return view;
}

void controllerSetView(id self, SEL, id view) {
    objc_setAssociatedObject(self, &gViewControllerViewKey, view, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

void controllerSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id controllerTitle(id self, SEL) { return objc_getAssociatedObject(self, &gTitleKey); }

void controllerSetTabBarItem(id self, SEL, id item) {
    objc_setAssociatedObject(self, &gTabBarItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id controllerTabBarItem(id self, SEL) { return objc_getAssociatedObject(self, &gTabBarItemKey); }

id controllerNavigationItem(id self, SEL) {
    id item = objc_getAssociatedObject(self, &gNavigationItemKey);
    if (item != nil) return item;
    Class cls = objc_getClass("UINavigationItem");
    if (cls == Nil) return nil;
    item = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)cls, sel_registerName("new"));
    objc_setAssociatedObject(self, &gNavigationItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return item;
}
id controllerNavigationController(id self, SEL) {
    return objc_getAssociatedObject(self, &gNavigationControllerKey);
}

NSArray* navigationControllers(id self) {
    NSArray* controllers = objc_getAssociatedObject(self, &gNavigationControllersKey);
    return controllers != nil ? controllers : @[];
}

id navigationInitWithRootViewController(id self, SEL, id root) {
    NSArray* controllers = root != nil ? @[root] : @[];
    objc_setAssociatedObject(self, &gNavigationControllersKey, controllers,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (root != nil) {
        objc_setAssociatedObject(root, &gNavigationControllerKey, self, OBJC_ASSOCIATION_ASSIGN);
        id container = controllerView(self, nullptr);
        id rootView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(root, sel_registerName("view"));
        if (container != nil && rootView != nil) viewAddSubview(container, nullptr, rootView);
    }
    return self;
}

id navigationTopViewController(id self, SEL) { return navigationControllers(self).lastObject; }
id navigationVisibleViewController(id self, SEL) { return navigationTopViewController(self, nullptr); }
id navigationViewControllers(id self, SEL) { return navigationControllers(self); }

id navigationBar(id self, SEL) {
    id bar = objc_getAssociatedObject(self, &gNavigationBarKey);
    if (bar != nil) return bar;
    Class cls = objc_getClass("UINavigationBar");
    if (cls == Nil) return nil;
    bar = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
        (id)cls, sel_registerName("alloc"));
    bar = reinterpret_cast<id (*)(id, SEL, CGRect)>(objc_msgSend)(
        bar, sel_registerName("initWithFrame:"), CGRectMake(0.0, 0.0, 320.0, 44.0));
    objc_setAssociatedObject(self, &gNavigationBarKey, bar, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    id container = controllerView(self, nullptr);
    if (container != nil && bar != nil) viewAddSubview(container, nullptr, bar);
    return bar;
}

void barSetTintColor(id self, SEL, id color) {
    objc_setAssociatedObject(self, &gTintColorKey, color, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id barTintColor(id self, SEL) { return objc_getAssociatedObject(self, &gTintColorKey); }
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
    objc_setAssociatedObject(self, &gTitleTextAttributesKey, attributes, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id barTitleTextAttributes(id self, SEL) {
    return objc_getAssociatedObject(self, &gTitleTextAttributesKey);
}

void navigationSetViewControllers(id self, SEL, id controllers) {
    NSArray* value = [controllers isKindOfClass:NSArray.class] ? controllers : @[];
    objc_setAssociatedObject(self, &gNavigationControllersKey, value,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    for (id controller in value)
        objc_setAssociatedObject(controller, &gNavigationControllerKey, self, OBJC_ASSOCIATION_ASSIGN);
}

void navigationPushViewController(id self, SEL, id controller, BOOL) {
    if (controller == nil) return;
    NSArray* old = navigationControllers(self);
    objc_setAssociatedObject(self, &gNavigationControllersKey,
                             [old arrayByAddingObject:controller], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(controller, &gNavigationControllerKey, self, OBJC_ASSOCIATION_ASSIGN);
}

id navigationPopViewController(id self, SEL, BOOL) {
    NSArray* old = navigationControllers(self);
    if (old.count <= 1) return nil;
    id popped = old.lastObject;
    objc_setAssociatedObject(self, &gNavigationControllersKey,
                             [old subarrayWithRange:NSMakeRange(0, old.count - 1)],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return popped;
}

id navigationItemInit(id self, SEL) { return self; }
void navigationItemSetLeft(id self, SEL, id item) {
    objc_setAssociatedObject(self, &gLeftBarButtonItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemLeft(id self, SEL) { return objc_getAssociatedObject(self, &gLeftBarButtonItemKey); }
void navigationItemSetRight(id self, SEL, id item) {
    objc_setAssociatedObject(self, &gRightBarButtonItemKey, item, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id navigationItemRight(id self, SEL) { return objc_getAssociatedObject(self, &gRightBarButtonItemKey); }

id barButtonInitTitle(id self, SEL, id title, int32_t style, id target, SEL action) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gStyleKey, @(style), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &gActionKey, NSStringFromSelector(action), OBJC_ASSOCIATION_COPY_NONATOMIC);
    return self;
}
void barButtonSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id barButtonTitle(id self, SEL) { return objc_getAssociatedObject(self, &gTitleKey); }

id scrollInitWithFrame(id self, SEL cmd, CGRect frame) { return viewInitWithFrame(self, cmd, frame); }
void scrollSetAlwaysBounceVertical(id self, SEL, BOOL enabled) {
    objc_setAssociatedObject(self, &gAlwaysBounceVerticalKey, @(enabled), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
BOOL scrollAlwaysBounceVertical(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gAlwaysBounceVerticalKey);
    return value != nil && value.boolValue;
}

id gestureInitTarget(id self, SEL, id target, SEL action) {
    objc_setAssociatedObject(self, &gTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &gActionKey, NSStringFromSelector(action), OBJC_ASSOCIATION_COPY_NONATOMIC);
    return self;
}
void gestureSetDelegate(id self, SEL, id delegate) {
    objc_setAssociatedObject(self, &gDelegateKey, delegate, OBJC_ASSOCIATION_ASSIGN);
}
void longPressSetDuration(id self, SEL, double duration) {
    objc_setAssociatedObject(self, &gMinimumPressDurationKey, @(duration), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

id activityInitStyle(id self, SEL, int32_t) { viewInit(self, nullptr); return self; }
void activitySetHides(id self, SEL, BOOL value) {
    objc_setAssociatedObject(self, &gHidesWhenStoppedKey, @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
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
id fontSystemSize(id receiver, SEL, double) { return fontSystem(receiver, nullptr); }

id tabBarItemInit(id self, SEL, id title, id image, int32_t tag) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, &gTagKey, @(tag), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return self;
}

void tabBarItemSetTitle(id self, SEL, id title) {
    objc_setAssociatedObject(self, &gTitleKey, title, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id tabBarItemTitle(id self, SEL) { return objc_getAssociatedObject(self, &gTitleKey); }
void tabBarItemSetImage(id self, SEL, id image) {
    objc_setAssociatedObject(self, &gImageKey, image, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id tabBarItemImage(id self, SEL) { return objc_getAssociatedObject(self, &gImageKey); }
void tabBarItemSetBadgeValue(id self, SEL, id value) {
    objc_setAssociatedObject(self, &gBadgeValueKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
id tabBarItemBadgeValue(id self, SEL) { return objc_getAssociatedObject(self, &gBadgeValueKey); }
int32_t tabBarItemTag(id self, SEL) {
    NSNumber* value = objc_getAssociatedObject(self, &gTagKey);
    return value != nil ? value.integerValue : 0;
}

id tabControllerTabBar(id self, SEL) {
    id tabBar = objc_getAssociatedObject(self, &gTabBarKey);
    if (tabBar != nil) return tabBar;
    Class cls = objc_getClass("UITabBar");
    if (cls == Nil) return nil;
    tabBar = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)cls, sel_registerName("new"));
    objc_setAssociatedObject(self, &gTabBarKey, tabBar, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return tabBar;
}

void tabControllerSetViewControllers(id self, SEL, id controllers) {
    NSArray* value = [controllers isKindOfClass:NSArray.class] ? controllers : @[];
    objc_setAssociatedObject(self, &gViewControllersKey, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (value.count == 0) return;
    id firstController = value.firstObject;
    id rootView = controllerView(self, nullptr);
    id childView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(firstController, sel_registerName("view"));
    if (rootView != nil && childView != nil) viewAddSubview(rootView, nullptr, childView);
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
id objectFactoryRect(id receiver, SEL, CGRect) { return objectFactory(receiver, nullptr); }
id objectFactoryRoundedRect(id receiver, SEL, CGRect, double) { return objectFactory(receiver, nullptr); }
void pathPoint(id, SEL, CGPoint) {}
void pathVoid(id, SEL) {}
void pathSetDouble(id, SEL, double) {}
void pathSetInteger(id, SEL, int32_t) {}

id applicationSharedApplication(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] { gSharedApplication = [[receiver alloc] init]; });
    return gSharedApplication;
}

id applicationKeyWindow(id, SEL) { return gKeyWindow; }
id applicationWindows(id, SEL) { return gKeyWindow != nil ? @[gKeyWindow] : @[]; }
void applicationSetDelegate(id self, SEL, id delegate) {
    objc_setAssociatedObject(self, &gApplicationDelegateKey, delegate, OBJC_ASSOCIATION_ASSIGN);
}
id applicationDelegate(id self, SEL) { return objc_getAssociatedObject(self, &gApplicationDelegateKey); }

id colorSingleton(id receiver, SEL) {
    return reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(receiver, sel_registerName("new"));
}

id colorWithRGBA(id receiver, SEL, float, float, float, float) {
    return colorSingleton(receiver, nullptr);
}

id colorWithWhite(id receiver, SEL, float, float) {
    return colorSingleton(receiver, nullptr);
}

id colorWithPatternImage(id receiver, SEL, id) {
    return colorSingleton(receiver, nullptr);
}

void colorSetFill(id, SEL) {}
void colorSetStroke(id, SEL) {}

id deviceCurrentDevice(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] { gCurrentDevice = [[receiver alloc] init]; });
    return gCurrentDevice;
}

id deviceSystemName(id, SEL) { return constantString(@"iOS"); }
id deviceSystemVersion(id, SEL) {
    const char* configured = std::getenv("MOSAIC_LEGACY32_IOS_VERSION");
    if (configured != nullptr && configured[0] != '\0') return [NSString stringWithUTF8String:configured];
    return constantString(@"10.3.4");
}
id deviceModel(id, SEL) { return constantString(@"iPhone"); }
id deviceLocalizedModel(id, SEL) { return constantString(@"iPhone"); }
id deviceName(id, SEL) { return constantString(@"Mosaic"); }
int32_t deviceUserInterfaceIdiom(id, SEL) {
    const char* configured = std::getenv("MOSAIC_LEGACY32_UI_IDIOM");
    return configured != nullptr && configured[0] != '\0'
        ? static_cast<int32_t>(std::strtol(configured, nullptr, 10)) : 0;
}
int32_t deviceOrientation(id, SEL) { return 1; }
BOOL deviceMultitaskingSupported(id, SEL) { return YES; }
id deviceIdentifierForVendor(id, SEL) {
    static NSUUID* identifier = [[NSUUID alloc]
        initWithUUIDString:@"4D4F5341-4943-4032-4249-544445564943"];
    return identifier;
}

id screenMainScreen(id receiver, SEL) {
    static std::once_flag once;
    std::call_once(once, [&] { gMainScreen = [[receiver alloc] init]; });
    return gMainScreen;
}

CGRect screenBounds(id, SEL) {
    const char* widthText = std::getenv("MOSAIC_LEGACY32_SCREEN_WIDTH");
    const char* heightText = std::getenv("MOSAIC_LEGACY32_SCREEN_HEIGHT");
    const double width = widthText != nullptr ? std::strtod(widthText, nullptr) : 320.0;
    const double height = heightText != nullptr ? std::strtod(heightText, nullptr) : 568.0;
    return CGRectMake(0.0, 0.0, width > 0 ? width : 320.0, height > 0 ? height : 568.0);
}

double screenScale(id, SEL) { return 2.0; }

bool addInstanceMethod(Class cls, const char* selectorName, IMP implementation, const char* encoding) {
    return class_addMethod(cls, sel_registerName(selectorName), implementation, encoding);
}

bool addClassMethod(Class cls, const char* selectorName, IMP implementation, const char* encoding) {
    Class meta = object_getClass(cls);
    return meta != Nil && class_addMethod(meta, sel_registerName(selectorName), implementation, encoding);
}

Class createClass(const char* name, const char* superclass) {
    if (Class existing = objc_getClass(name); existing != Nil) return existing;
    Class base = objc_getClass(superclass);
    if (base == Nil) return Nil;
    Class cls = objc_allocateClassPair(base, name, 0);
    if (cls != Nil) objc_registerClassPair(cls);
    return cls;
}

BOOL responderCanBecomeFirstResponder(id, SEL) { return NO; }
BOOL responderBecomeFirstResponder(id, SEL) { return NO; }
BOOL responderResignFirstResponder(id, SEL) { return YES; }
id responderNextResponder(id, SEL) { return nil; }

void registerUIResponder() {
    Class cls = createClass("UIResponder", "NSObject");
    if (cls == Nil) return;
    addInstanceMethod(cls, "canBecomeFirstResponder", reinterpret_cast<IMP>(responderCanBecomeFirstResponder), "B@:");
    addInstanceMethod(cls, "becomeFirstResponder", reinterpret_cast<IMP>(responderBecomeFirstResponder), "B@:");
    addInstanceMethod(cls, "resignFirstResponder", reinterpret_cast<IMP>(responderResignFirstResponder), "B@:");
    addInstanceMethod(cls, "nextResponder", reinterpret_cast<IMP>(responderNextResponder), "@@:");
}

void registerUIView() {
    Class cls = createClass("UIView", "UIResponder");
    if (cls == Nil) return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(viewInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(viewInitWithFrame), "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "frame", reinterpret_cast<IMP>(viewFrame), "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "setFrame:", reinterpret_cast<IMP>(viewSetFrame), "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "bounds", reinterpret_cast<IMP>(viewBounds), "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "center", reinterpret_cast<IMP>(viewCenter), "{CGPoint=dd}@:");
    addInstanceMethod(cls, "setCenter:", reinterpret_cast<IMP>(viewSetCenter), "v@:{CGPoint=dd}");
    addInstanceMethod(cls, "addSubview:", reinterpret_cast<IMP>(viewAddSubview), "v@:@");
    addInstanceMethod(cls, "superview", reinterpret_cast<IMP>(viewSuperview), "@@:");
    addInstanceMethod(cls, "setHidden:", reinterpret_cast<IMP>(viewSetHidden), "v@:B");
    addInstanceMethod(cls, "isHidden", reinterpret_cast<IMP>(viewIsHidden), "B@:");
    addInstanceMethod(cls, "hidden", reinterpret_cast<IMP>(viewIsHidden), "B@:");
    addInstanceMethod(cls, "setAlpha:", reinterpret_cast<IMP>(viewSetAlpha), "v@:d");
    addInstanceMethod(cls, "alpha", reinterpret_cast<IMP>(viewAlpha), "d@:");
    addInstanceMethod(cls, "setBackgroundColor:", reinterpret_cast<IMP>(viewSetBackgroundColor), "v@:@");
    addInstanceMethod(cls, "backgroundColor", reinterpret_cast<IMP>(viewBackgroundColor), "@@:");
    addInstanceMethod(cls, "setAutoresizingMask:", reinterpret_cast<IMP>(viewSetAutoresizingMask), "v@:I");
    addInstanceMethod(cls, "autoresizingMask", reinterpret_cast<IMP>(viewAutoresizingMask), "I@:");
    addInstanceMethod(cls, "setUserInteractionEnabled:", reinterpret_cast<IMP>(viewSetUserInteractionEnabled), "v@:B");
    addInstanceMethod(cls, "isUserInteractionEnabled", reinterpret_cast<IMP>(viewUserInteractionEnabled), "B@:");
    addInstanceMethod(cls, "addGestureRecognizer:", reinterpret_cast<IMP>(viewAddGestureRecognizer), "v@:@");
    addInstanceMethod(cls, "subviews", reinterpret_cast<IMP>(viewSubviews), "@@:");
    addInstanceMethod(cls, "removeFromSuperview", reinterpret_cast<IMP>(viewRemoveFromSuperview), "v@:");
}

void registerUILabel() {
    Class cls = createClass("UILabel", "UIView");
    if (cls == Nil) return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(labelInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(labelInitWithFrame), "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "setText:", reinterpret_cast<IMP>(labelSetText), "v@:@");
    addInstanceMethod(cls, "text", reinterpret_cast<IMP>(labelText), "@@:");
    addInstanceMethod(cls, "setTextAlignment:", reinterpret_cast<IMP>(labelSetTextAlignment), "v@:i");
    addInstanceMethod(cls, "textAlignment", reinterpret_cast<IMP>(labelTextAlignment), "i@:");
    addInstanceMethod(cls, "setTextColor:", reinterpret_cast<IMP>(labelSetTextColor), "v@:@");
    addInstanceMethod(cls, "textColor", reinterpret_cast<IMP>(labelTextColor), "@@:");
    addInstanceMethod(cls, "setFont:", reinterpret_cast<IMP>(labelSetFont), "v@:@");
    addInstanceMethod(cls, "font", reinterpret_cast<IMP>(labelFont), "@@:");
    addInstanceMethod(cls, "setNumberOfLines:", reinterpret_cast<IMP>(labelSetNumberOfLines), "v@:i");
    addInstanceMethod(cls, "numberOfLines", reinterpret_cast<IMP>(labelNumberOfLines), "i@:");
    addInstanceMethod(cls, "sizeToFit", reinterpret_cast<IMP>(labelSizeToFit), "v@:");
}

void registerUIViewController() {
    Class cls = createClass("UIViewController", "UIResponder");
    if (cls == Nil) return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(controllerInit), "@@:");
    addInstanceMethod(cls, "view", reinterpret_cast<IMP>(controllerView), "@@:");
    addInstanceMethod(cls, "setView:", reinterpret_cast<IMP>(controllerSetView), "v@:@");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(controllerSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(controllerTitle), "@@:");
    addInstanceMethod(cls, "setTabBarItem:", reinterpret_cast<IMP>(controllerSetTabBarItem), "v@:@");
    addInstanceMethod(cls, "tabBarItem", reinterpret_cast<IMP>(controllerTabBarItem), "@@:");
    addInstanceMethod(cls, "navigationItem", reinterpret_cast<IMP>(controllerNavigationItem), "@@:");
    addInstanceMethod(cls, "navigationController", reinterpret_cast<IMP>(controllerNavigationController), "@@:");
}

void registerUINavigationController() {
    Class cls = createClass("UINavigationController", "UIViewController");
    if (cls == Nil) return;
    addInstanceMethod(cls, "initWithRootViewController:",
                      reinterpret_cast<IMP>(navigationInitWithRootViewController), "@@:@");
    addInstanceMethod(cls, "topViewController", reinterpret_cast<IMP>(navigationTopViewController), "@@:");
    addInstanceMethod(cls, "visibleViewController", reinterpret_cast<IMP>(navigationVisibleViewController), "@@:");
    addInstanceMethod(cls, "viewControllers", reinterpret_cast<IMP>(navigationViewControllers), "@@:");
    addInstanceMethod(cls, "setViewControllers:", reinterpret_cast<IMP>(navigationSetViewControllers), "v@:@");
    addInstanceMethod(cls, "pushViewController:animated:",
                      reinterpret_cast<IMP>(navigationPushViewController), "v@:@B");
    addInstanceMethod(cls, "popViewControllerAnimated:",
                      reinterpret_cast<IMP>(navigationPopViewController), "@@:B");
    addInstanceMethod(cls, "navigationBar", reinterpret_cast<IMP>(navigationBar), "@@:");
}

void registerUINavigationBar() {
    Class cls = createClass("UINavigationBar", "UIView");
    if (cls == Nil) return;
    addInstanceMethod(cls, "setTintColor:", reinterpret_cast<IMP>(barSetTintColor), "v@:@");
    addInstanceMethod(cls, "tintColor", reinterpret_cast<IMP>(barTintColor), "@@:");
    addInstanceMethod(cls, "setBarStyle:", reinterpret_cast<IMP>(barSetStyle), "v@:i");
    addInstanceMethod(cls, "barStyle", reinterpret_cast<IMP>(barStyle), "i@:");
    addInstanceMethod(cls, "setBackgroundImage:forBarMetrics:",
                      reinterpret_cast<IMP>(barSetBackgroundImage), "v@:@i");
    addInstanceMethod(cls, "setTitleTextAttributes:",
                      reinterpret_cast<IMP>(barSetTitleTextAttributes), "v@:@");
    addInstanceMethod(cls, "titleTextAttributes",
                      reinterpret_cast<IMP>(barTitleTextAttributes), "@@:");
}

void registerUITabBar() {
    createClass("UITabBar", "UIView");
}

void registerUINavigationItem() {
    Class cls = createClass("UINavigationItem", "NSObject");
    if (cls == Nil) return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(navigationItemInit), "@@:");
    addInstanceMethod(cls, "setLeftBarButtonItem:", reinterpret_cast<IMP>(navigationItemSetLeft), "v@:@");
    addInstanceMethod(cls, "leftBarButtonItem", reinterpret_cast<IMP>(navigationItemLeft), "@@:");
    addInstanceMethod(cls, "setRightBarButtonItem:", reinterpret_cast<IMP>(navigationItemSetRight), "v@:@");
    addInstanceMethod(cls, "rightBarButtonItem", reinterpret_cast<IMP>(navigationItemRight), "@@:");
}

void registerUIBarButtonItem() {
    Class cls = createClass("UIBarButtonItem", "NSObject");
    if (cls == Nil) return;
    addInstanceMethod(cls, "initWithTitle:style:target:action:",
                      reinterpret_cast<IMP>(barButtonInitTitle), "@@:@i@:");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(barButtonSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(barButtonTitle), "@@:");
}

void registerUIScrollView() {
    Class cls = createClass("UIScrollView", "UIView");
    if (cls == Nil) return;
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(scrollInitWithFrame),
                      "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "setAlwaysBounceVertical:", reinterpret_cast<IMP>(scrollSetAlwaysBounceVertical), "v@:B");
    addInstanceMethod(cls, "alwaysBounceVertical", reinterpret_cast<IMP>(scrollAlwaysBounceVertical), "B@:");
}

void registerGestureRecognizers() {
    Class base = createClass("UIGestureRecognizer", "NSObject");
    if (base != Nil) {
        addInstanceMethod(base, "initWithTarget:action:", reinterpret_cast<IMP>(gestureInitTarget), "@@:@:");
        addInstanceMethod(base, "setDelegate:", reinterpret_cast<IMP>(gestureSetDelegate), "v@:@");
    }
    Class longPress = createClass("UILongPressGestureRecognizer", "UIGestureRecognizer");
    if (longPress != Nil)
        addInstanceMethod(longPress, "setMinimumPressDuration:", reinterpret_cast<IMP>(longPressSetDuration), "v@:d");
    createClass("UITapGestureRecognizer", "UIGestureRecognizer");
}

void registerUIActivityIndicatorView() {
    Class cls = createClass("UIActivityIndicatorView", "UIView");
    if (cls == Nil) return;
    addInstanceMethod(cls, "initWithActivityIndicatorStyle:", reinterpret_cast<IMP>(activityInitStyle), "@@:i");
    addInstanceMethod(cls, "setHidesWhenStopped:", reinterpret_cast<IMP>(activitySetHides), "v@:B");
    addInstanceMethod(cls, "startAnimating", reinterpret_cast<IMP>(activityStart), "v@:");
    addInstanceMethod(cls, "stopAnimating", reinterpret_cast<IMP>(activityStop), "v@:");
    addInstanceMethod(cls, "isAnimating", reinterpret_cast<IMP>(activityAnimating), "B@:");
}

void registerUIFont() {
    // AppKit loads UIFoundation, which already owns a private macOS UIFont.
    // Never graft Legacy32 UIKit methods onto that host class.
    Class cls = createClass("MosaicLegacy32UIFont", "NSObject");
    if (cls == Nil) return;
    addClassMethod(cls, "systemFontOfSize:", reinterpret_cast<IMP>(fontSystemSize), "@@:d");
    addClassMethod(cls, "boldSystemFontOfSize:", reinterpret_cast<IMP>(fontSystemSize), "@@:d");
}

void registerUITabBarItem() {
    Class cls = createClass("UITabBarItem", "NSObject");
    if (cls == Nil) return;
    addInstanceMethod(cls, "initWithTitle:image:tag:", reinterpret_cast<IMP>(tabBarItemInit), "@@:@@i");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(tabBarItemSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(tabBarItemTitle), "@@:");
    addInstanceMethod(cls, "setImage:", reinterpret_cast<IMP>(tabBarItemSetImage), "v@:@");
    addInstanceMethod(cls, "image", reinterpret_cast<IMP>(tabBarItemImage), "@@:");
    addInstanceMethod(cls, "setBadgeValue:", reinterpret_cast<IMP>(tabBarItemSetBadgeValue), "v@:@");
    addInstanceMethod(cls, "badgeValue", reinterpret_cast<IMP>(tabBarItemBadgeValue), "@@:");
    addInstanceMethod(cls, "tag", reinterpret_cast<IMP>(tabBarItemTag), "i@:");
}

void registerUITabBarController() {
    Class cls = createClass("UITabBarController", "UIViewController");
    if (cls == Nil) return;
    addInstanceMethod(cls, "tabBar", reinterpret_cast<IMP>(tabControllerTabBar), "@@:");
    addInstanceMethod(cls, "setViewControllers:", reinterpret_cast<IMP>(tabControllerSetViewControllers), "v@:@");
    addInstanceMethod(cls, "viewControllers", reinterpret_cast<IMP>(tabControllerViewControllers), "@@:");
    addInstanceMethod(cls, "setSelectedIndex:", reinterpret_cast<IMP>(tabControllerSetSelectedIndex), "v@:I");
    addInstanceMethod(cls, "selectedIndex", reinterpret_cast<IMP>(tabControllerSelectedIndex), "I@:");
}

void registerUIImage() { createClass("UIImage", "NSObject"); }

void registerUIBezierPath() {
    Class cls = createClass("UIBezierPath", "NSObject");
    if (cls == Nil) return;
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
    if (cls == Nil) return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(windowInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(windowInitWithFrame), "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "setRootViewController:", reinterpret_cast<IMP>(windowSetRootViewController), "v@:@");
    addInstanceMethod(cls, "rootViewController", reinterpret_cast<IMP>(windowRootViewController), "@@:");
    addInstanceMethod(cls, "makeKeyAndVisible", reinterpret_cast<IMP>(windowMakeKeyAndVisible), "v@:");
    addInstanceMethod(cls, "isKeyWindow", reinterpret_cast<IMP>(windowIsKeyWindow), "B@:");
}

void registerUIApplication() {
    Class cls = createClass("UIApplication", "UIResponder");
    if (cls == Nil) return;
    addClassMethod(cls, "sharedApplication", reinterpret_cast<IMP>(applicationSharedApplication), "@@:");
    addInstanceMethod(cls, "keyWindow", reinterpret_cast<IMP>(applicationKeyWindow), "@@:");
    addInstanceMethod(cls, "windows", reinterpret_cast<IMP>(applicationWindows), "@@:");
    addInstanceMethod(cls, "setDelegate:", reinterpret_cast<IMP>(applicationSetDelegate), "v@:@");
    addInstanceMethod(cls, "delegate", reinterpret_cast<IMP>(applicationDelegate), "@@:");
}

void registerUIColor() {
    Class cls = createClass("UIColor", "NSObject");
    if (cls == Nil) return;
    static const char* const singletonSelectors[] = {
        "blackColor", "darkGrayColor", "lightGrayColor", "whiteColor", "grayColor",
        "redColor", "greenColor", "blueColor", "cyanColor", "yellowColor",
        "magentaColor", "orangeColor", "purpleColor", "brownColor", "clearColor",
        "groupTableViewBackgroundColor", "lightTextColor", "darkTextColor"
    };
    for (const char* selector : singletonSelectors) {
        addClassMethod(cls, selector, reinterpret_cast<IMP>(colorSingleton), "@@:");
    }
    addClassMethod(cls, "colorWithRed:green:blue:alpha:",
                   reinterpret_cast<IMP>(colorWithRGBA), "@@:ffff");
    addClassMethod(cls, "colorWithWhite:alpha:",
                   reinterpret_cast<IMP>(colorWithWhite), "@@:ff");
    addClassMethod(cls, "colorWithPatternImage:",
                   reinterpret_cast<IMP>(colorWithPatternImage), "@@:@");
    addInstanceMethod(cls, "setFill", reinterpret_cast<IMP>(colorSetFill), "v@:");
    addInstanceMethod(cls, "setStroke", reinterpret_cast<IMP>(colorSetStroke), "v@:");
}

void registerUIDevice() {
    Class cls = createClass("UIDevice", "NSObject");
    if (cls == Nil) return;
    addClassMethod(cls, "currentDevice", reinterpret_cast<IMP>(deviceCurrentDevice), "@@:");
    addInstanceMethod(cls, "systemName", reinterpret_cast<IMP>(deviceSystemName), "@@:");
    addInstanceMethod(cls, "systemVersion", reinterpret_cast<IMP>(deviceSystemVersion), "@@:");
    addInstanceMethod(cls, "model", reinterpret_cast<IMP>(deviceModel), "@@:");
    addInstanceMethod(cls, "localizedModel", reinterpret_cast<IMP>(deviceLocalizedModel), "@@:");
    addInstanceMethod(cls, "name", reinterpret_cast<IMP>(deviceName), "@@:");
    addInstanceMethod(cls, "userInterfaceIdiom", reinterpret_cast<IMP>(deviceUserInterfaceIdiom), "i@:");
    addInstanceMethod(cls, "orientation", reinterpret_cast<IMP>(deviceOrientation), "i@:");
    addInstanceMethod(cls, "isMultitaskingSupported", reinterpret_cast<IMP>(deviceMultitaskingSupported), "B@:");
    addInstanceMethod(cls, "identifierForVendor", reinterpret_cast<IMP>(deviceIdentifierForVendor), "@@:");
}

void registerUIScreen() {
    Class cls = createClass("UIScreen", "NSObject");
    if (cls == Nil) return;
    addClassMethod(cls, "mainScreen", reinterpret_cast<IMP>(screenMainScreen), "@@:");
    addInstanceMethod(cls, "bounds", reinterpret_cast<IMP>(screenBounds), "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "applicationFrame", reinterpret_cast<IMP>(screenBounds), "{CGRect={CGPoint=dd}{CGSize=dd}}@:");
    addInstanceMethod(cls, "scale", reinterpret_cast<IMP>(screenScale), "d@:");
    addInstanceMethod(cls, "nativeScale", reinterpret_cast<IMP>(screenScale), "d@:");
}

void initializeUIKitCompat() {
    registerUIResponder();
    registerUIView();
    registerUILabel();
    registerUIViewController();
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
}

void ensureUIKitCompat() { std::call_once(gUIKitCompatOnce, initializeUIKitCompat); }

#endif  // TARGET_OS_OSX

}  // namespace

Class resolveAppleUIKit32CompatClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
    if (className == "UIFont") return objc_getClass("MosaicLegacy32UIFont");
#endif
    const std::string name(className);
    return objc_getClass(name.c_str());
}

Class resolveAppleUIKit32CompatMetaClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
    if (className == "UIFont") return objc_getMetaClass("MosaicLegacy32UIFont");
#endif
    const std::string name(className);
    return objc_getMetaClass(name.c_str());
}

void bindAppleUIKit32CompatGuestObject(uintptr_t hostObject, uint32_t guestObject) {
#if TARGET_OS_OSX
    if (hostObject == 0 || guestObject == 0) return;
    id object = (__bridge id)reinterpret_cast<void*>(hostObject);
    objc_setAssociatedObject(object, &gGuestObjectKey, @(guestObject),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
#else
    (void)hostObject;
    (void)guestObject;
#endif
}

bool consumeAppleUIKit32CompatLifecycleRequest(AppleUIKit32LifecycleRequest& request) {
    request = {};
#if TARGET_OS_OSX
    std::scoped_lock lock(gLifecycleRequestMutex);
    if (gLifecycleRequests.empty()) return false;
    request = std::move(gLifecycleRequests.front());
    gLifecycleRequests.pop_front();
    return true;
#else
    return false;
#endif
}

}  // namespace mosaic::legacy32::detail

#endif
