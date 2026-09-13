#if defined(__APPLE__)

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <TargetConditionals.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include "AppleUIKit32Compat.h"
#include <mosaic/appkit/UIKitPresenter.h>

#include <cstdlib>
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
    view = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)((id)viewClass, sel_registerName("new"));
    objc_setAssociatedObject(self, &gViewControllerViewKey, view, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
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

NSArray* navigationControllers(id self) {
    NSArray* controllers = objc_getAssociatedObject(self, &gNavigationControllersKey);
    return controllers != nil ? controllers : @[];
}

id navigationInitWithRootViewController(id self, SEL, id root) {
    NSArray* controllers = root != nil ? @[root] : @[];
    objc_setAssociatedObject(self, &gNavigationControllersKey, controllers,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (root != nil) {
        id container = controllerView(self, nullptr);
        id rootView = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(root, sel_registerName("view"));
        if (container != nil && rootView != nil) viewAddSubview(container, nullptr, rootView);
    }
    return self;
}

id navigationTopViewController(id self, SEL) { return navigationControllers(self).lastObject; }
id navigationVisibleViewController(id self, SEL) { return navigationTopViewController(self, nullptr); }
id navigationViewControllers(id self, SEL) { return navigationControllers(self); }

void navigationSetViewControllers(id self, SEL, id controllers) {
    NSArray* value = [controllers isKindOfClass:NSArray.class] ? controllers : @[];
    objc_setAssociatedObject(self, &gNavigationControllersKey, value,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

void navigationPushViewController(id self, SEL, id controller, BOOL) {
    if (controller == nil) return;
    NSArray* old = navigationControllers(self);
    objc_setAssociatedObject(self, &gNavigationControllersKey,
                             [old arrayByAddingObject:controller], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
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

id tabBarItemInit(id self, SEL, id title, id image, NSInteger tag) {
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
NSInteger tabBarItemTag(id self, SEL) {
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

void tabControllerSetSelectedIndex(id self, SEL, NSUInteger index) {
    objc_setAssociatedObject(self, &gSelectedIndexKey, @(index), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
NSUInteger tabControllerSelectedIndex(id self, SEL) {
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
void pathSetInteger(id, SEL, NSInteger) {}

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
    addInstanceMethod(cls, "addSubview:", reinterpret_cast<IMP>(viewAddSubview), "v@:@");
    addInstanceMethod(cls, "superview", reinterpret_cast<IMP>(viewSuperview), "@@:");
    addInstanceMethod(cls, "setHidden:", reinterpret_cast<IMP>(viewSetHidden), "v@:B");
    addInstanceMethod(cls, "isHidden", reinterpret_cast<IMP>(viewIsHidden), "B@:");
    addInstanceMethod(cls, "hidden", reinterpret_cast<IMP>(viewIsHidden), "B@:");
    addInstanceMethod(cls, "setAlpha:", reinterpret_cast<IMP>(viewSetAlpha), "v@:d");
    addInstanceMethod(cls, "alpha", reinterpret_cast<IMP>(viewAlpha), "d@:");
    addInstanceMethod(cls, "setBackgroundColor:", reinterpret_cast<IMP>(viewSetBackgroundColor), "v@:@");
    addInstanceMethod(cls, "backgroundColor", reinterpret_cast<IMP>(viewBackgroundColor), "@@:");
}

void registerUILabel() {
    Class cls = createClass("UILabel", "UIView");
    if (cls == Nil) return;
    addInstanceMethod(cls, "init", reinterpret_cast<IMP>(labelInit), "@@:");
    addInstanceMethod(cls, "initWithFrame:", reinterpret_cast<IMP>(labelInitWithFrame), "@@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    addInstanceMethod(cls, "setText:", reinterpret_cast<IMP>(labelSetText), "v@:@");
    addInstanceMethod(cls, "text", reinterpret_cast<IMP>(labelText), "@@:");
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
}

void registerUITabBar() {
    createClass("UITabBar", "UIView");
}

void registerUITabBarItem() {
    Class cls = createClass("UITabBarItem", "NSObject");
    if (cls == Nil) return;
    addInstanceMethod(cls, "initWithTitle:image:tag:", reinterpret_cast<IMP>(tabBarItemInit), "@@:@@q");
    addInstanceMethod(cls, "setTitle:", reinterpret_cast<IMP>(tabBarItemSetTitle), "v@:@");
    addInstanceMethod(cls, "title", reinterpret_cast<IMP>(tabBarItemTitle), "@@:");
    addInstanceMethod(cls, "setImage:", reinterpret_cast<IMP>(tabBarItemSetImage), "v@:@");
    addInstanceMethod(cls, "image", reinterpret_cast<IMP>(tabBarItemImage), "@@:");
    addInstanceMethod(cls, "setBadgeValue:", reinterpret_cast<IMP>(tabBarItemSetBadgeValue), "v@:@");
    addInstanceMethod(cls, "badgeValue", reinterpret_cast<IMP>(tabBarItemBadgeValue), "@@:");
    addInstanceMethod(cls, "tag", reinterpret_cast<IMP>(tabBarItemTag), "q@:");
}

void registerUITabBarController() {
    Class cls = createClass("UITabBarController", "UIViewController");
    if (cls == Nil) return;
    addInstanceMethod(cls, "tabBar", reinterpret_cast<IMP>(tabControllerTabBar), "@@:");
    addInstanceMethod(cls, "setViewControllers:", reinterpret_cast<IMP>(tabControllerSetViewControllers), "v@:@");
    addInstanceMethod(cls, "viewControllers", reinterpret_cast<IMP>(tabControllerViewControllers), "@@:");
    addInstanceMethod(cls, "setSelectedIndex:", reinterpret_cast<IMP>(tabControllerSetSelectedIndex), "v@:Q");
    addInstanceMethod(cls, "selectedIndex", reinterpret_cast<IMP>(tabControllerSelectedIndex), "Q@:");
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
    addInstanceMethod(cls, "setLineCapStyle:", reinterpret_cast<IMP>(pathSetInteger), "v@:q");
    addInstanceMethod(cls, "setLineJoinStyle:", reinterpret_cast<IMP>(pathSetInteger), "v@:q");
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
#endif
    const std::string name(className);
    return objc_getClass(name.c_str());
}

Class resolveAppleUIKit32CompatMetaClass(std::string_view className) {
#if TARGET_OS_OSX
    ensureUIKitCompat();
#endif
    const std::string name(className);
    return objc_getMetaClass(name.c_str());
}

}  // namespace mosaic::legacy32::detail

#endif
