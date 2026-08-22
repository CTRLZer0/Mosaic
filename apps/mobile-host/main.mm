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
using InitializeWindow = id (*)(id, SEL, GuestRect, uint64_t, uint64_t, BOOL);
using MessageVoidObject = void (*)(id, SEL, id);

id makeCompatibilityWindow(UIWindowScene* scene) {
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
    reinterpret_cast<MessageVoidObject>(objc_msgSend)(
        window, sel_registerName("makeKeyAndOrderFront:"), nil);
    return window;
}

}  // namespace

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) id compatibilityWindow;
@end

@implementation MosaicMobileSceneDelegate

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                options:(UISceneConnectionOptions*)connectionOptions {
    (void)session;
    (void)connectionOptions;
    if (![scene isKindOfClass:UIWindowScene.class]) {
        return;
    }
    self.compatibilityWindow = makeCompatibilityWindow((UIWindowScene*)scene);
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
