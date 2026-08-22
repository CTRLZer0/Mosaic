#import <UIKit/UIKit.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <cstdint>

#include <mosaic/appkit/AppKitCompat.h>

namespace {

struct GuestPoint {
    double x;
    double y;
};

struct GuestSize {
    double width;
    double height;
};

struct GuestRect {
    GuestPoint origin;
    GuestSize size;
};

using MessageId = id (*)(id, SEL);
using MessageIdObject = id (*)(id, SEL, id);
using MessageIdTitleTargetAction = id (*)(id, SEL, id, id, SEL);
using InitializeWindow = id (*)(id, SEL, GuestRect, uint64_t, uint64_t, BOOL);
using MessageVoidObject = void (*)(id, SEL, id);
using MessageVoidRect = void (*)(id, SEL, GuestRect);
using MessageVoidInteger = void (*)(id, SEL, uint64_t);

id makeCompatibilityWindow(UIWindowScene* scene, id actionTarget) {
    mosaic::appkit::AppKitCompat compatibility;
    compatibility.setHostScene((__bridge void*)scene);
    const auto status = compatibility.initializeRuntime();
    if (!status || compatibility.presentationBackend() !=
                       mosaic::appkit::PresentationBackend::UIKit) {
        return nil;
    }

    Class windowClass = objc_getClass("NSWindow");
    if (windowClass == nullptr) {
        return nil;
    }
    id window = reinterpret_cast<MessageId>(objc_msgSend)(
        reinterpret_cast<id>(windowClass), sel_registerName("alloc"));
    window = reinterpret_cast<InitializeWindow>(objc_msgSend)(
        window, sel_registerName("initWithContentRect:styleMask:backing:defer:"),
        GuestRect{{0, 0}, {720, 480}}, 0, 0, NO);
    reinterpret_cast<MessageVoidObject>(objc_msgSend)(
        window, sel_registerName("setTitle:"), @"Mosaic Mobile Runtime");

    id contentView = reinterpret_cast<MessageId>(objc_msgSend)(
        window, sel_registerName("contentView"));
    Class textFieldClass = objc_getClass("NSTextField");
    id label = nil;
    if (contentView != nil && textFieldClass != nullptr) {
        label = reinterpret_cast<MessageIdObject>(objc_msgSend)(
            reinterpret_cast<id>(textFieldClass), sel_registerName("labelWithString:"),
            @"This NSTextField is rendered by UIKit");
        reinterpret_cast<MessageVoidRect>(objc_msgSend)(
            label, sel_registerName("setFrame:"), GuestRect{{28, 50}, {664, 40}});
        reinterpret_cast<MessageVoidInteger>(objc_msgSend)(
            label, sel_registerName("setAlignment:"), 1);
        reinterpret_cast<MessageVoidObject>(objc_msgSend)(
            contentView, sel_registerName("addSubview:"), label);
        Class buttonClass = objc_getClass("NSButton");
        if (buttonClass != nullptr) {
            id button = reinterpret_cast<MessageIdTitleTargetAction>(objc_msgSend)(
                reinterpret_cast<id>(buttonClass),
                sel_registerName("buttonWithTitle:target:action:"), @"Run guest action",
                actionTarget, sel_registerName("compatibilityButtonPressed:"));
            reinterpret_cast<MessageVoidRect>(objc_msgSend)(
                button, sel_registerName("setFrame:"), GuestRect{{250, 12}, {220, 36}});
            reinterpret_cast<MessageVoidObject>(objc_msgSend)(
                contentView, sel_registerName("addSubview:"), button);
        }
    }
    reinterpret_cast<MessageVoidObject>(objc_msgSend)(
        window, sel_registerName("makeKeyAndOrderFront:"), nil);
    return window;
}

}  // namespace

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) id compatibilityWindow;
@end

@implementation MosaicMobileSceneDelegate

- (void)compatibilityButtonPressed:(id)sender {
    (void)sender;
    NSLog(@"UIKit dispatched NSButton target/action into the compatibility host");
}

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                options:(UISceneConnectionOptions*)connectionOptions {
    (void)session;
    (void)connectionOptions;
    if (![scene isKindOfClass:UIWindowScene.class]) {
        return;
    }
    self.compatibilityWindow = makeCompatibilityWindow((UIWindowScene*)scene, self);
}

@end

@interface MosaicMobileAppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation MosaicMobileAppDelegate

- (UISceneConfiguration*)application:(UIApplication*)application
    configurationForConnectingSceneSession:(UISceneSession*)connectingSceneSession
                                   options:(UISceneConnectionOptions*)options {
    (void)application;
    (void)options;
    UISceneConfiguration* configuration =
        [[UISceneConfiguration alloc] initWithName:@"Mosaic Mobile"
                                      sessionRole:connectingSceneSession.role];
    configuration.delegateClass = MosaicMobileSceneDelegate.class;
    return configuration;
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil,
                                 NSStringFromClass(MosaicMobileAppDelegate.class));
    }
}
